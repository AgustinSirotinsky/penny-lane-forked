#include "journal.h"
 
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/string.h>
 
static FILE*    journal_file   = NULL;
static char*    journal_path   = NULL;
static t_log*   journal_logger = NULL;
static uint32_t journal_tam_bloque = 0;
static uint32_t journal_retardo_commit = 0;
 
// Serializa la escritura al archivo del journal (un asiento por vez queda contiguo).
static pthread_mutex_t mutex_journal = PTHREAD_MUTEX_INITIALIZER;
 
// ID incremental de asientos (único dentro de la ejecución, arranca en 1).
static uint32_t siguiente_id = 1;
static pthread_mutex_t mutex_id = PTHREAD_MUTEX_INITIALIZER;

// Devuelve el mayor ID de asiento ya registrado en el journal (0 si no existe),
// para que los IDs sigan siendo únicos entre ejecuciones.
static uint32_t mayor_id_en_journal(const char* path) {
    FILE* f = fopen(path, "r");
    if (f == NULL) return 0;

    uint32_t mayor = 0;
    char* linea = NULL;
    size_t capacidad = 0;
    while (getline(&linea, &capacidad, f) != -1) {
        uint32_t id;
        if (sscanf(linea, "RECORD_STARTED: %u", &id) == 1 && id > mayor) {
            mayor = id;
        }
    }
    free(linea);
    fclose(f);
    return mayor;
}

// true si el journal existe y su última línea quedó cortada (sin '\n'), por ejemplo por un kill -9
static bool termina_cortado(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;

    bool cortado = false;
    if (fseek(f, -1, SEEK_END) == 0) {
        cortado = fgetc(f) != '\n';
    }
    fclose(f);
    return cortado;
}

// fflush + fsync: lo escrito en el journal queda efectivamente en disco
static bool persistir_journal(void) {
    return fflush(journal_file) == 0 && fsync(fileno(journal_file)) == 0;
}

// Helper interno: ruta del journal dentro de PATH_STORAGE (se devuelve con malloc).
static char* armar_path_journal(t_config* config) {
    char* path_storage = config_get_string_value(config, "PATH_STORAGE");
    bool termina_en_barra = string_ends_with(path_storage, "/");
    return string_from_format("%s%sjournal.log", path_storage, termina_en_barra ? "" : "/");
}

bool journal_descartar(t_config* config, t_log* logger) {
    char* path = armar_path_journal(config);
    bool ok = true;
    if (remove(path) == 0) {
        log_info(logger, "## Journal del volumen anterior descartado: %s", path);
    } else if (errno != ENOENT) {
        log_error(logger, "journal: no se pudo borrar %s (%s)", path, strerror(errno));
        ok = false;
    }
    free(path);
    return ok;
}
 
bool journal_iniciar(uint32_t tam_bloque, t_config* config, t_log* logger) {
    journal_logger = logger;
    journal_tam_bloque = tam_bloque;
    journal_retardo_commit = (uint32_t) config_get_int_value(config, "RETARDO_COMMIT");
 
    journal_path = armar_path_journal(config);

    // Los IDs continúan desde el mayor ya registrado en el journal
    siguiente_id = mayor_id_en_journal(journal_path) + 1;
 
    // Escritura secuencial: abrimos en modo append de texto.
    journal_file = fopen(journal_path, "a");
    if (journal_file == NULL) {
        log_error(logger, "journal: no se pudo abrir %s (%s). ¿Existe el directorio PATH_STORAGE?",
                  journal_path, strerror(errno));
        return false;
    }
        // Si la última línea quedó cortada, la cerramos para no pegarle el próximo asiento
    if (termina_cortado(journal_path)) {
        fputc('\n', journal_file);
        persistir_journal();
    }
    log_info(logger, "## Journal iniciado en %s", journal_path);
    return true;
}
 
void journal_destroy(void) {
    if (journal_file != NULL) {
        fflush(journal_file);
        fclose(journal_file);
        journal_file = NULL;
    }
    free(journal_path);
    journal_path = NULL;
}
 
// --- Asientos ---
 
t_asiento* asiento_crear(void) {
	    t_asiento* a = calloc(1, sizeof(t_asiento));
    if (a == NULL) return NULL;
 
    pthread_mutex_lock(&mutex_id);
    a->id = siguiente_id++;
    pthread_mutex_unlock(&mutex_id);
 
    a->modificaciones = list_create();
    return a;
}
 
static void modificacion_destroy(void* elem) {
    t_modificacion* m = elem;
    if (m->tipo == OP_WRITE) free(m->contenido);
    free(m);
}
 
void asiento_destroy(t_asiento* asiento) {
    if (asiento == NULL) return;
    list_destroy_and_destroy_elements(asiento->modificaciones, modificacion_destroy);
    free(asiento);
}
 
void asiento_agregar_dir(t_asiento* a, uint32_t indice, const t_entrada_directorio* entrada) {
    t_modificacion* m = calloc(1, sizeof(t_modificacion));
    m->tipo    = OP_DIR;
    m->indice  = indice;
    m->entrada = *entrada;
    list_add(a->modificaciones, m);
}
 
void asiento_agregar_fat(t_asiento* a, uint32_t indice, uint32_t valor) {
    t_modificacion* m = calloc(1, sizeof(t_modificacion));
    m->tipo      = OP_FAT;
    m->indice    = indice;
    m->valor_fat = valor;
    list_add(a->modificaciones, m);
}
 
void asiento_agregar_write(t_asiento* a, uint32_t nro_bloque, const char* nombre, const void* contenido) {
    t_modificacion* m = calloc(1, sizeof(t_modificacion));
    m->tipo   = OP_WRITE;
    m->indice = nro_bloque;
    snprintf(m->nombre, FS_NOMBRE_LEN, "%s", nombre);
    m->contenido = malloc(journal_tam_bloque);
    memcpy(m->contenido, contenido, journal_tam_bloque);
    list_add(a->modificaciones, m);
}
 
// --- Escritura del asiento ---
 
// Devuelve (con malloc) el contenido de un bloque en caracteres hexadecimales.
static char* bloque_a_hexa(const void* contenido) {
    const uint8_t* bytes = contenido;
    char* hexa = malloc((size_t) journal_tam_bloque * 2 + 1);
    for (uint32_t i = 0; i < journal_tam_bloque; i++) {
        sprintf(hexa + i * 2, "%02X", bytes[i]);
    }
    hexa[journal_tam_bloque * 2] = '\0';
    return hexa;
}
 
// Arma la descripción human-readable de una modificación (para journal y log).
static char* describir_modificacion(const t_modificacion* m) {
    switch (m->tipo) {
	            case OP_DIR:
            return string_from_format(
                "OP_DIR: Directorio %u - Estado %u - Checkpoint \"%s\" - Tamaño %u - Bloque Inicial 0x%08X",
                m->indice, (unsigned) m->entrada.estado, m->entrada.nombre,
                m->entrada.tamanio, m->entrada.bloque_inicial);
        case OP_FAT:
            return string_from_format(
                "OP_FAT: Entrada 0x%08X -> Valor 0x%08X", m->indice, m->valor_fat);
        case OP_WRITE: {
            char* hexa = bloque_a_hexa(m->contenido);
            char* desc = string_from_format(
                "OP_WRITE: Bloque 0x%08X - Contenido: %s", m->indice, hexa);
            free(hexa);
            return desc;
        }
    }
    return string_duplicate("OP_DESCONOCIDA");
}
 
bool journal_escribir_asiento(t_asiento* a) {
    pthread_mutex_lock(&mutex_journal);
 
    bool ok = true;
    log_info(journal_logger, "## Asiento iniciado: %u", a->id);
    if (fprintf(journal_file, "RECORD_STARTED: %u\n", a->id) < 0) ok = false;
 
    for (int i = 0; ok && i < list_size(a->modificaciones); i++) {
        t_modificacion* m = list_get(a->modificaciones, i);
        char* desc = describir_modificacion(m);
        log_info(journal_logger, "## Asiento: %u - Modificacion: %s", a->id, desc);
        if (fprintf(journal_file, "%s\n", desc) < 0) ok = false;
        free(desc);
    }
 
        // Las modificaciones quedan en disco antes de esperar el COMMIT: si el proceso
    // muere durante la espera, el asiento sin commit queda en el journal y se descarta
    if (ok) ok = persistir_journal();

    // Esperamos RETARDO_COMMIT antes de marcar el asiento como completado.
    if (ok) {
        usleep(journal_retardo_commit * 1000);
        ok = fprintf(journal_file, "RECORD_COMMITED %u\n", a->id) >= 0 && persistir_journal();
    }

    if (ok) {
        log_info(journal_logger, "## Nueva marca en asiento: %u: - COMMIT", a->id);
    } else {
        log_error(journal_logger, "journal: error al escribir el asiento %u (%s)",
                  a->id, strerror(errno));
    }
 
    pthread_mutex_unlock(&mutex_journal);
    return ok;
}
 
bool journal_marcar_applied(t_asiento* a) {
    pthread_mutex_lock(&mutex_journal);
 
    bool ok = fprintf(journal_file, "RECORD_APPLIED %u\n", a->id) >= 0;
    fflush(journal_file);
    if (ok) {
        log_info(journal_logger, "## Nueva marca en asiento: %u: - APPLIED", a->id);
    } else {
        log_error(journal_logger, "journal: error al marcar APPLIED el asiento %u (%s)",
                  a->id, strerror(errno));
    }
 
    pthread_mutex_unlock(&mutex_journal);
    return ok;
}
 
// --- Lectura del journal (recuperación) ---

static int valor_hexa(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Convierte el contenido hexa de un OP_WRITE en tam_bloque bytes
static bool hexa_a_bloque(const char* hexa, uint8_t* destino) {
    if (strlen(hexa) != (size_t) journal_tam_bloque * 2) return false;
    for (uint32_t i = 0; i < journal_tam_bloque; i++) {
        int alto = valor_hexa(hexa[2 * i]);
        int bajo = valor_hexa(hexa[2 * i + 1]);
        if (alto < 0 || bajo < 0) return false;
        destino[i] = (uint8_t) (alto * 16 + bajo);
    }
    return true;
}

static bool parsear_op_dir(const char* linea, t_modificacion* m) {
    uint32_t indice, estado, tamanio, bloque;
    int pos = 0;
    if (sscanf(linea, "OP_DIR: Directorio %u - Estado %u - Checkpoint \"%n", &indice, &estado, &pos) != 2
        || pos == 0) {
        return false;
    }
    const char* nombre = linea + pos;
    const char* fin_nombre = strstr(nombre, "\" - Tamaño ");
    if (fin_nombre == NULL || fin_nombre - nombre >= FS_NOMBRE_LEN) return false;
    if (sscanf(fin_nombre, "\" - Tamaño %u - Bloque Inicial 0x%X", &tamanio, &bloque) != 2) return false;

    m->tipo   = OP_DIR;
    m->indice = indice;
    memset(&m->entrada, 0, sizeof(m->entrada));
    m->entrada.estado = (uint8_t) estado;
    memcpy(m->entrada.nombre, nombre, fin_nombre - nombre);
    m->entrada.tamanio        = tamanio;
    m->entrada.bloque_inicial = bloque;
    return true;
}

static bool parsear_op_fat(const char* linea, t_modificacion* m) {
    uint32_t indice, valor;
    if (sscanf(linea, "OP_FAT: Entrada 0x%X -> Valor 0x%X", &indice, &valor) != 2) return false;
    m->tipo      = OP_FAT;
    m->indice    = indice;
    m->valor_fat = valor;
    return true;
}

static bool parsear_op_write(const char* linea, t_modificacion* m) {
    uint32_t bloque;
    int pos = 0;
    if (sscanf(linea, "OP_WRITE: Bloque 0x%X - Contenido: %n", &bloque, &pos) != 1 || pos == 0) {
        return false;
    }
    uint8_t* contenido = malloc(journal_tam_bloque);
    if (!hexa_a_bloque(linea + pos, contenido)) {
        free(contenido);
        return false;
    }
    m->tipo      = OP_WRITE;
    m->indice    = bloque;
    m->contenido = contenido;
    return true;
}

// Último asiento leído con ese ID (las marcas corresponden al más reciente)
static t_asiento* buscar_asiento(t_list* asientos, uint32_t id) {
    for (int i = list_size(asientos) - 1; i >= 0; i--) {
        t_asiento* a = list_get(asientos, i);
        if (a->id == id) return a;
    }
    return NULL;
}

// Las líneas OP_WRITE no guardan el nombre del checkpoint: se toma del OP_DIR
// del mismo asiento, para el log de acceso a bloque al re-aplicar
static void completar_nombres(t_asiento* a) {
    const char* nombre = "";
    for (int i = 0; i < list_size(a->modificaciones); i++) {
        t_modificacion* m = list_get(a->modificaciones, i);
        if (m->tipo == OP_DIR) nombre = m->entrada.nombre;
    }
    for (int i = 0; i < list_size(a->modificaciones); i++) {
        t_modificacion* m = list_get(a->modificaciones, i);
        if (m->tipo == OP_WRITE) snprintf(m->nombre, FS_NOMBRE_LEN, "%s", nombre);
    }
}

t_list* journal_leer_asientos(void) {
    t_list* asientos = list_create();
    FILE* f = fopen(journal_path, "r");
    if (f == NULL) return asientos;  // sin journal no hay nada que recuperar

    t_asiento* actual = NULL;  // asiento al que pertenecen las modificaciones leídas
    char* linea = NULL;
    size_t capacidad = 0;
    while (getline(&linea, &capacidad, f) != -1) {
        linea[strcspn(linea, "\r\n")] = '\0';
        if (linea[0] == '\0') continue;

        uint32_t id;
        if (sscanf(linea, "RECORD_STARTED: %u", &id) == 1) {
            actual = calloc(1, sizeof(t_asiento));
            actual->id = id;
            actual->modificaciones = list_create();
            list_add(asientos, actual);
        } else if (sscanf(linea, "RECORD_COMMITED %u", &id) == 1) {
            t_asiento* a = buscar_asiento(asientos, id);
            if (a != NULL) a->commit = true;
        } else if (sscanf(linea, "RECORD_APPLIED %u", &id) == 1) {
            t_asiento* a = buscar_asiento(asientos, id);
            if (a != NULL) a->applied = true;
        } else if (actual != NULL) {
            t_modificacion* m = calloc(1, sizeof(t_modificacion));
            if (parsear_op_dir(linea, m) || parsear_op_fat(linea, m) || parsear_op_write(linea, m)) {
                list_add(actual->modificaciones, m);
            } else {
                free(m);
                actual->corrupto = true;
                log_debug(journal_logger, "journal: línea no reconocida en el asiento %u", actual->id);
            }
        }
    }
    free(linea);
    fclose(f);

    for (int i = 0; i < list_size(asientos); i++) {
        completar_nombres(list_get(asientos, i));
    }
    return asientos;
}
