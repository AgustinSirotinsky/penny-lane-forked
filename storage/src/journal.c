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
 
bool journal_iniciar(uint32_t tam_bloque, t_config* config, t_log* logger) {
    journal_logger = logger;
    journal_tam_bloque = tam_bloque;
    journal_retardo_commit = (uint32_t) config_get_int_value(config, "RETARDO_COMMIT");
 
    char* path_storage = config_get_string_value(config, "PATH_STORAGE");
    bool termina_en_barra = string_ends_with(path_storage, "/");
    journal_path = string_from_format("%s%sjournal.log", path_storage, termina_en_barra ? "" : "/");

    // Los IDs continúan desde el mayor ya registrado en el journal
    siguiente_id = mayor_id_en_journal(journal_path) + 1;
 
    // Escritura secuencial: abrimos en modo append de texto.
    journal_file = fopen(journal_path, "a");
    if (journal_file == NULL) {
        log_error(logger, "journal: no se pudo abrir %s (%s). ¿Existe el directorio PATH_STORAGE?",
                  journal_path, strerror(errno));
        return false;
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
    t_asiento* a = malloc(sizeof(t_asiento));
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
                "OP_DIR: Directorio %u - Checkpoint \"%s\" - Tamaño %u - Bloque Inicial 0x%08X",
                m->indice, m->entrada.nombre, m->entrada.tamanio, m->entrada.bloque_inicial);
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
 
    // Esperamos RETARDO_COMMIT antes de marcar el asiento como completado.
    if (ok) {
        usleep(journal_retardo_commit * 1000);
        if (fprintf(journal_file, "RECORD_COMMITED %u\n", a->id) < 0) ok = false;
    }
 
    // El asiento debe estar efectivamente en disco antes de continuar.
    if (ok) {
        fflush(journal_file);
        fsync(fileno(journal_file));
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
 
