#include "fs.h"
#include "journal.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/string.h>

// Mutex único del volumen: cada operación pública lo toma completa
static pthread_mutex_t mutex_fs = PTHREAD_MUTEX_INITIALIZER;

// bloque_inicial de un checkpoint de 0 bytes (el bloque 0 es el superbloque, nunca es de datos)
#define FS_SIN_BLOQUES 0

// No hay entrada libre en el directorio
#define SIN_ENTRADA_LIBRE UINT32_MAX

// Redondeo hacia arriba de una división entera (ceil(a / b)) sin floats.
static uint32_t div_techo(uint32_t a, uint32_t b) {
    return (uint32_t) (((uint64_t) a + b - 1) / b);
}

// Offset en bytes del inicio de un bloque dentro del archivo del volumen.
static size_t offset_de_bloque(t_filesystem* fs, uint32_t nro_bloque) {
    return (size_t) nro_bloque * (size_t) fs->tam_bloque;
}

// Escribe `cantidad` bytes en `offset` del archivo del volumen.
static bool escribir_en(t_filesystem* fs, size_t offset, const void* datos, size_t cantidad) {
    if (fseek(fs->archivo, (long) offset, SEEK_SET) != 0) {
        log_error(fs->logger, "fs: fseek falló en offset %zu (%s)", offset, strerror(errno));
        return false;
    }
    size_t escritos = fwrite(datos, 1, cantidad, fs->archivo);
    if (escritos != cantidad) {
        log_error(fs->logger, "fs: fwrite escribió %zu de %zu bytes en offset %zu",
                  escritos, cantidad, offset);
        return false;
    }
    return true;
}

// Lee `cantidad` bytes desde `offset` del archivo del volumen.
static bool leer_de(t_filesystem* fs, size_t offset, void* destino, size_t cantidad) {
    if (fseek(fs->archivo, (long) offset, SEEK_SET) != 0) {
        log_error(fs->logger, "fs: fseek falló en offset %zu (%s)", offset, strerror(errno));
        return false;
    }
    size_t leidos = fread(destino, 1, cantidad, fs->archivo);
    if (leidos != cantidad) {
        log_error(fs->logger, "fs: fread leyó %zu de %zu bytes en offset %zu",
                  leidos, cantidad, offset);
        return false;
    }
    return true;
}

// Offset en bytes de la entrada `indice` de la FAT (arranca donde arranca su región).
static size_t offset_entrada_fat(t_filesystem* fs, uint32_t indice) {
    return offset_de_bloque(fs, fs->bloque_fat) + (size_t) indice * FS_ENTRADA_FAT_SIZE;
}

// Offset en bytes de la entrada `indice` del directorio.
static size_t offset_entrada_dir(t_filesystem* fs, uint32_t indice) {
    return offset_de_bloque(fs, fs->bloque_directorio) + (size_t) indice * FS_ENTRADA_DIR_SIZE;
}

static bool calcular_layout(t_filesystem* fs) {
    // La FAT tiene una entrada (uint32_t) por cada bloque del FS.
    size_t bytes_fat = (size_t) fs->cant_bloques * FS_ENTRADA_FAT_SIZE;
    fs->bloques_fat = div_techo((uint32_t) bytes_fat, fs->tam_bloque);

    fs->bloque_superbloque = 0;
    fs->bloque_fat         = 1;
    fs->bloque_directorio  = fs->bloque_fat + fs->bloques_fat;
    fs->bloque_datos       = fs->bloque_directorio + fs->bloques_directorio;

    // Metadata = superbloque + FAT + directorio. El resto son datos.
    uint32_t bloques_metadata = 1 + fs->bloques_fat + fs->bloques_directorio;
    if (bloques_metadata >= fs->cant_bloques) {
        log_error(fs->logger,
                  "fs: la metadata (%u bloques) no entra en el FS (%u bloques). "
                  "Revisar CANT_BLOQUES / TAM_BLOQUE / BLOQUES_DIRECTORIO.",
                  bloques_metadata, fs->cant_bloques);
        return false;
    }
    fs->cant_bloques_datos = fs->cant_bloques - bloques_metadata;

    // Cantidad de entradas de directorio que entran en su región.
    size_t bytes_dir = (size_t) fs->bloques_directorio * fs->tam_bloque;
    fs->cant_entradas_dir = (uint32_t) (bytes_dir / FS_ENTRADA_DIR_SIZE);

    fs->tam_volumen = (size_t) fs->cant_bloques * fs->tam_bloque;
    return true;
}

// Formateo del volumen

// Escribe el bloque 0: superbloque + padding de ceros hasta completar el bloque.
static bool escribir_superbloque(t_filesystem* fs) {
    uint8_t* bloque = calloc(1, fs->tam_bloque);
    if (bloque == NULL) {
        log_error(fs->logger, "fs: sin memoria para el superbloque");
        return false;
    }

    t_superbloque* sb = (t_superbloque*) bloque;
    // La firma ocupa 11 bytes SIN '\0' final: memcpy en vez de strcpy.
    memcpy(sb->firma, FS_MAGIC, FS_MAGIC_LEN);
    sb->tam_bloque         = fs->tam_bloque;
    sb->cant_bloques       = fs->cant_bloques;
    sb->bloques_directorio = fs->bloques_directorio;

    bool ok = escribir_en(fs, offset_de_bloque(fs, fs->bloque_superbloque), bloque, fs->tam_bloque);
    free(bloque);
    return ok;
}

// Escribe la FAT completa
static bool escribir_fat_inicial(t_filesystem* fs) {
    // Reservamos la región de la FAT alineada a bloque (rellena con ceros).
    size_t bytes_fat_region = (size_t) fs->bloques_fat * fs->tam_bloque;
    uint32_t* fat = calloc(1, bytes_fat_region);
    if (fat == NULL) {
        log_error(fs->logger, "fs: sin memoria para la FAT (%zu bytes)", bytes_fat_region);
        return false;
    }

    // Una entrada por cada bloque del FS
    for (uint32_t i = 0; i < fs->cant_bloques; i++) {
        if (i < fs->bloque_datos) {
            fat[i] = FS_BLOQUE_RESERVADO;
        } else {
            fat[i] = FS_BLOQUE_LIBRE;
        }
    }
    // Las posiciones sobrantes del último bloque de la FAT (más allá de
    // cant_bloques) ya quedaron en 0 por el calloc.

    bool ok = escribir_en(fs, offset_de_bloque(fs, fs->bloque_fat), fat, bytes_fat_region);
    free(fat);
    return ok;
}

// Escribe el directorio completo con todas las entradas libres.
static bool escribir_directorio_inicial(t_filesystem* fs) {
    size_t bytes_dir_region = (size_t) fs->bloques_directorio * fs->tam_bloque;
    // calloc deja todo en 0: estado = FS_ENTRADA_LIBRE, nombre vacío, tam 0, bloque 0.
    uint8_t* dir = calloc(1, bytes_dir_region);
    if (dir == NULL) {
        log_error(fs->logger, "fs: sin memoria para el directorio (%zu bytes)", bytes_dir_region);
        return false;
    }
    bool ok = escribir_en(fs, offset_de_bloque(fs, fs->bloque_directorio), dir, bytes_dir_region);
    free(dir);
    return ok;
}

static bool fs_formatear(t_filesystem* fs) {
    log_info(fs->logger, "## Formateando filesystem: %u bloques de %u bytes "
             "(FAT: %u bloques, Directorio: %u bloques, Datos: %u bloques)",
             fs->cant_bloques, fs->tam_bloque, fs->bloques_fat,
             fs->bloques_directorio, fs->cant_bloques_datos);

    if (!escribir_superbloque(fs))        return false;
    if (!escribir_fat_inicial(fs))        return false;
    if (!escribir_directorio_inicial(fs)) return false;

    fflush(fs->archivo);
    log_info(fs->logger, "## Filesystem formateado correctamente en %s", fs->path_volumen);
    return true;
}

// Montaje / desmontaje

// Lee los parámetros de formato desde la config del Storage.
static bool cargar_parametros(t_filesystem* fs, t_config* config) {
    if (!config_has_property(config, "TAM_BLOQUE") ||
        !config_has_property(config, "CANT_BLOQUES") ||
        !config_has_property(config, "BLOQUES_DIRECTORIO") ||
        !config_has_property(config, "RETARDO_ACCESO_BLOQUE") ||
        !config_has_property(config, "PATH_STORAGE")) {
        log_error(fs->logger, "fs: faltan claves de config (se requieren TAM_BLOQUE, CANT_BLOQUES, "
                  "BLOQUES_DIRECTORIO, RETARDO_ACCESO_BLOQUE, PATH_STORAGE)");
        return false;
    }

    fs->tam_bloque         = (uint32_t) config_get_int_value(config, "TAM_BLOQUE");
    fs->cant_bloques       = (uint32_t) config_get_int_value(config, "CANT_BLOQUES");
    fs->bloques_directorio = (uint32_t) config_get_int_value(config, "BLOQUES_DIRECTORIO");
    fs->retardo_acceso     = (uint32_t) config_get_int_value(config, "RETARDO_ACCESO_BLOQUE");

    if (fs->tam_bloque == 0 || fs->cant_bloques == 0 || fs->bloques_directorio == 0) {
        log_error(fs->logger, "fs: TAM_BLOQUE, CANT_BLOQUES y BLOQUES_DIRECTORIO deben ser > 0");
        return false;
    }
    // Una entrada de FAT (4 bytes) y una de directorio (32 bytes) deben entrar en un bloque.
    if (fs->tam_bloque < FS_ENTRADA_DIR_SIZE) {
        log_error(fs->logger, "fs: TAM_BLOQUE (%u) es menor que una entrada de directorio (%d bytes)",
                  fs->tam_bloque, FS_ENTRADA_DIR_SIZE);
        return false;
    }

    // Ruta del archivo del volumen dentro del PATH_STORAGE.
    char* path_storage = config_get_string_value(config, "PATH_STORAGE");
    bool termina_en_barra = string_ends_with(path_storage, "/");
    fs->path_volumen = string_from_format("%s%sbloques.dat",
                                          path_storage, termina_en_barra ? "" : "/");
    return true;
}

// Estado del archivo del volumen al iniciar.
typedef enum {
    VOLUMEN_NO_EXISTE,   // hay que crearlo y formatearlo (p.26)
    VOLUMEN_VALIDO,      // existe y tiene la firma FAT32_TRAIN: se monta
    VOLUMEN_INVALIDO     // existe pero no tiene firma válida: error, no se toca
} t_estado_volumen;

// Chequea si el archivo del volumen ya existe y tiene una firma válida.
static t_estado_volumen estado_volumen(t_filesystem* fs) {
    FILE* f = fopen(fs->path_volumen, "rb");
    if (f == NULL) {
        return VOLUMEN_NO_EXISTE;
    }

    char firma[FS_MAGIC_LEN];
    size_t leidos = fread(firma, 1, FS_MAGIC_LEN, f);
    fclose(f);

    if (leidos != FS_MAGIC_LEN || memcmp(firma, FS_MAGIC, FS_MAGIC_LEN) != 0) {
        return VOLUMEN_INVALIDO;
    }
    return VOLUMEN_VALIDO;
}

// Compara el superbloque del volumen existente con los valores del config. Si no coinciden, loguea los datos del volumen y los valores a poner en el config
static bool superbloque_coincide_con_config(t_filesystem* fs) {
    t_superbloque sb;
    if (!fs_leer_superbloque(fs, &sb)) {
        log_error(fs->logger, "fs: no se pudo leer el superbloque de %s", fs->path_volumen);
        return false;
    }

    if (sb.tam_bloque         == fs->tam_bloque &&
        sb.cant_bloques       == fs->cant_bloques &&
        sb.bloques_directorio == fs->bloques_directorio) {
        return true;
    }

    log_error(fs->logger, "fs: el volumen %s no coincide con el archivo de configuración",
              fs->path_volumen);
    log_error(fs->logger, "fs:   TAM_BLOQUE         -> volumen: %u | config: %u",
              sb.tam_bloque, fs->tam_bloque);
    log_error(fs->logger, "fs:   CANT_BLOQUES       -> volumen: %u | config: %u",
              sb.cant_bloques, fs->cant_bloques);
    log_error(fs->logger, "fs:   BLOQUES_DIRECTORIO -> volumen: %u | config: %u",
              sb.bloques_directorio, fs->bloques_directorio);
    log_error(fs->logger, "fs: modificar el config con TAM_BLOQUE=%u, CANT_BLOQUES=%u, "
              "BLOQUES_DIRECTORIO=%u y volver a ejecutar "
              "(o borrar %s para formatear uno nuevo, perdiendo los checkpoints)",
              sb.tam_bloque, sb.cant_bloques, sb.bloques_directorio, fs->path_volumen);
    return false;
}

t_filesystem* fs_iniciar(t_config* config, t_log* logger) {
    t_filesystem* fs = calloc(1, sizeof(t_filesystem));
    if (fs == NULL) return NULL;
    fs->logger = logger;

    if (!cargar_parametros(fs, config)) {
        fs_destroy(fs);
        return NULL;
    }
    if (!calcular_layout(fs)) {
        fs_destroy(fs);
        return NULL;
    }

    t_estado_volumen estado = estado_volumen(fs);

    if (estado == VOLUMEN_INVALIDO) {
        // La spec sólo pide formatear si el archivo NO existe. Si existe pero
        // no es un FAT32_TRAIN, no lo pisamos: abortamos para no perder datos.
        log_error(fs->logger, "fs: el archivo %s existe pero no tiene la firma %s",
                  fs->path_volumen, FS_MAGIC);
        fs_destroy(fs);
        return NULL;
    }

    if (estado == VOLUMEN_NO_EXISTE) {
        FILE* crear = fopen(fs->path_volumen, "w+b");
        if (crear == NULL) {
            log_error(fs->logger, "fs: no se pudo crear el archivo del volumen %s (%s). "
                      "¿Existe el directorio PATH_STORAGE?",
                      fs->path_volumen, strerror(errno));
            fs_destroy(fs);
            return NULL;
        }
        fs->archivo = crear;

        // Pre-dimensionamos el archivo al tamaño total del volumen (todo ceros).
        if (fseek(fs->archivo, (long) fs->tam_volumen - 1, SEEK_SET) != 0 ||
            fputc('\0', fs->archivo) == EOF) {
            log_error(fs->logger, "fs: no se pudo dimensionar el volumen a %zu bytes", fs->tam_volumen);
            fs_destroy(fs);
            return NULL;
        }
        fflush(fs->archivo);

        if (!fs_formatear(fs)) {
            fs_destroy(fs);
            return NULL;
        }
    } else {
        fs->archivo = fopen(fs->path_volumen, "r+b");
        if (fs->archivo == NULL) {
            log_error(fs->logger, "fs: no se pudo abrir el volumen existente %s (%s)",
                      fs->path_volumen, strerror(errno));
            fs_destroy(fs);
            return NULL;
        }
	        // Sin buffer de stdio: cada escritura llega al kernel en el momento (sobrevive a un kill -9)
        setvbuf(fs->archivo, NULL, _IONBF, 0);
        if (!superbloque_coincide_con_config(fs)) {
            fs_destroy(fs);
            return NULL;
        }
        log_info(fs->logger, "## Filesystem montado desde %s (%u bloques de %u bytes)",
                 fs->path_volumen, fs->cant_bloques, fs->tam_bloque);
    }
    return fs;
}

void fs_destroy(t_filesystem* fs) {
    if (fs == NULL) return;
    if (fs->archivo != NULL) {
        fflush(fs->archivo);
        fclose(fs->archivo);
    }
    free(fs->path_volumen);
    free(fs);
}

// Accesores de bajo nivel: cada acceso a una entrada de FAT, una entrada de directorio
// o un bloque de datos espera RETARDO_ACCESO_BLOQUE

static void esperar_acceso(t_filesystem* fs) {
    usleep(fs->retardo_acceso * 1000);
}

// Lee un bloque de datos completo (log obligatorio de acceso a bloque)
static bool bloque_leer(t_filesystem* fs, const char* nombre, uint32_t nro_bloque, void* destino) {
    if (nro_bloque < fs->bloque_datos || nro_bloque >= fs->cant_bloques) {
        log_error(fs->logger, "fs: bloque %u fuera de la región de datos", nro_bloque);
        return false;
    }
    esperar_acceso(fs);
    log_info(fs->logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, nro_bloque);
    return leer_de(fs, offset_de_bloque(fs, nro_bloque), destino, fs->tam_bloque);
}

// Escribe un bloque de datos completo (log obligatorio de acceso a bloque)
static bool bloque_escribir(t_filesystem* fs, const char* nombre, uint32_t nro_bloque, const void* origen) {
    if (nro_bloque < fs->bloque_datos || nro_bloque >= fs->cant_bloques) {
        log_error(fs->logger, "fs: bloque %u fuera de la región de datos", nro_bloque);
        return false;
    }
    esperar_acceso(fs);
    log_info(fs->logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, nro_bloque);
    return escribir_en(fs, offset_de_bloque(fs, nro_bloque), origen, fs->tam_bloque);
}

// Lee una entrada de la FAT (log obligatorio de acceso a FAT)
static bool fat_leer(t_filesystem* fs, uint32_t indice, uint32_t* valor) {
    if (indice >= fs->cant_bloques) {
        log_error(fs->logger, "fs: FAT índice fuera de rango (%u >= %u)", indice, fs->cant_bloques);
        return false;
    }
    esperar_acceso(fs);
    if (!leer_de(fs, offset_entrada_fat(fs, indice), valor, FS_ENTRADA_FAT_SIZE)) {
        return false;
    }
    log_info(fs->logger, "## Acceso FAT - Entrada: %u - Valor: 0x%08X", indice, *valor);
    return true;
}

// Escribe una entrada de la FAT (log obligatorio de acceso a FAT)
static bool fat_escribir(t_filesystem* fs, uint32_t indice, uint32_t valor) {
    if (indice >= fs->cant_bloques) {
        log_error(fs->logger, "fs: FAT índice fuera de rango (%u >= %u)", indice, fs->cant_bloques);
        return false;
    }
    esperar_acceso(fs);
    log_info(fs->logger, "## Acceso FAT - Entrada: %u - Valor: 0x%08X", indice, valor);
    return escribir_en(fs, offset_entrada_fat(fs, indice), &valor, FS_ENTRADA_FAT_SIZE);
}

static bool directorio_leer(t_filesystem* fs, uint32_t indice, t_entrada_directorio* destino) {
    if (indice >= fs->cant_entradas_dir) {
        log_error(fs->logger, "fs: directorio índice fuera de rango (%u >= %u)",
                  indice, fs->cant_entradas_dir);
        return false;
    }
    esperar_acceso(fs);
    return leer_de(fs, offset_entrada_dir(fs, indice), destino, FS_ENTRADA_DIR_SIZE);
}

static bool directorio_escribir(t_filesystem* fs, uint32_t indice, const t_entrada_directorio* origen) {
    if (indice >= fs->cant_entradas_dir) {
        log_error(fs->logger, "fs: directorio índice fuera de rango (%u >= %u)",
                  indice, fs->cant_entradas_dir);
        return false;
    }
    esperar_acceso(fs);
    return escribir_en(fs, offset_entrada_dir(fs, indice), origen, FS_ENTRADA_DIR_SIZE);
}

// Helpers de las operaciones (se llaman con mutex_fs tomado)

typedef enum {
    BUSQUEDA_ENCONTRADA,
    BUSQUEDA_NO_ENCONTRADA,
    BUSQUEDA_ERROR
} t_busqueda;

static bool nombre_valido(const char* nombre) {
    return nombre != NULL && nombre[0] != '\0' && strlen(nombre) < FS_NOMBRE_LEN;
}

static uint32_t bloques_necesarios(t_filesystem* fs, uint32_t tamanio) {
    return div_techo(tamanio, fs->tam_bloque);
}

// Busca el nombre en el directorio. Si no está, deja en indice_libre la primera entrada libre
static t_busqueda buscar_entrada(t_filesystem* fs, const char* nombre, uint32_t* indice,
                                 t_entrada_directorio* entrada, uint32_t* indice_libre) {
    *indice_libre = SIN_ENTRADA_LIBRE;
    for (uint32_t i = 0; i < fs->cant_entradas_dir; i++) {
        t_entrada_directorio actual;
        if (!directorio_leer(fs, i, &actual)) {
            return BUSQUEDA_ERROR;
        }
        if (actual.estado == FS_ENTRADA_OCUPADA) {
            if (strncmp(actual.nombre, nombre, FS_NOMBRE_LEN) == 0) {
                *indice  = i;
                *entrada = actual;
                return BUSQUEDA_ENCONTRADA;
            }
        } else if (*indice_libre == SIN_ENTRADA_LIBRE) {
            *indice_libre = i;
        }
    }
    return BUSQUEDA_NO_ENCONTRADA;
}

// Devuelve (con malloc) los primeros `cantidad` bloques de la cadena, o NULL si está corrupta
static uint32_t* leer_cadena(t_filesystem* fs, uint32_t bloque_inicial, uint32_t cantidad) {
    uint32_t* bloques = malloc(sizeof(uint32_t) * (cantidad > 0 ? cantidad : 1));
    if (bloques == NULL || cantidad == 0) {
        return bloques;
    }

    bloques[0] = bloque_inicial;
    for (uint32_t i = 0; i < cantidad; i++) {
        // Todo bloque de la cadena tiene que estar en la región de datos
        if (bloques[i] < fs->bloque_datos || bloques[i] >= fs->cant_bloques) {
            log_error(fs->logger, "fs: cadena corrupta, bloque %u fuera de la región de datos", bloques[i]);
            free(bloques);
            return NULL;
        }
        if (i + 1 < cantidad) {
            uint32_t valor;
            if (!fat_leer(fs, bloques[i], &valor)) {
                free(bloques);
                return NULL;
            }
            bloques[i + 1] = valor & FS_MASCARA_BLOQUE;
        }
    }
    return bloques;
}

// Busca `cantidad` bloques libres en la región de datos. Sólo lee la FAT
static t_fs_resultado buscar_bloques_libres(t_filesystem* fs, uint32_t cantidad, uint32_t* destino) {
    uint32_t encontrados = 0;
    for (uint32_t b = fs->bloque_datos; b < fs->cant_bloques && encontrados < cantidad; b++) {
        uint32_t valor;
        if (!fat_leer(fs, b, &valor)) {
            return FS_ERROR_IO;
        }
        if (valor == FS_BLOQUE_LIBRE) {
            destino[encontrados++] = b;
        }
    }
    return encontrados == cantidad ? FS_OK : FS_ERROR_SIN_ESPACIO;
}

// Aplica efectivamente al volumen todas las modificaciones de un asiento.
// Idempotente: cada op escribe el valor final, re-aplicar no altera el resultado.
static bool asiento_aplicar(t_filesystem* fs, t_asiento* asiento) {
    for (int i = 0; i < list_size(asiento->modificaciones); i++) {
        t_modificacion* m = list_get(asiento->modificaciones, i);
        bool ok;
        switch (m->tipo) {
            case OP_FAT:
                ok = fat_escribir(fs, m->indice, m->valor_fat);
                break;
            case OP_WRITE:
                ok = bloque_escribir(fs, m->nombre, m->indice, m->contenido);
                break;
            case OP_DIR:
                ok = directorio_escribir(fs, m->indice, &m->entrada);
                break;
            default:
                ok = false;
                break;
        }
        if (!ok) return false;
    }
    return true;
}

static t_fs_resultado guardar(t_filesystem* fs, const char* nombre, const void* contenido, uint32_t tamanio) {
    uint32_t indice, indice_libre;
    t_entrada_directorio entrada;
 
    t_busqueda busqueda = buscar_entrada(fs, nombre, &indice, &entrada, &indice_libre);
    if (busqueda == BUSQUEDA_ERROR) return FS_ERROR_IO;
 
    if (busqueda == BUSQUEDA_NO_ENCONTRADA) {
        if (indice_libre == SIN_ENTRADA_LIBRE) {
            log_error(fs->logger, "## ERROR - Directorio lleno al intentar guardar: %s", nombre);
            return FS_ERROR_DIRECTORIO_LLENO;
        }
        indice = indice_libre;
        memset(&entrada, 0, sizeof(entrada));
    }
 
    uint32_t n_viejo = (busqueda == BUSQUEDA_ENCONTRADA) ? bloques_necesarios(fs, entrada.tamanio) : 0;
    uint32_t n_nuevo = bloques_necesarios(fs, tamanio);
 
    uint32_t* viejos = leer_cadena(fs, entrada.bloque_inicial, n_viejo);
    if (viejos == NULL) return FS_ERROR_IO;
 
    uint32_t* nuevos = malloc(sizeof(uint32_t) * (n_nuevo > 0 ? n_nuevo : 1));
    if (nuevos == NULL) {
        free(viejos);
        return FS_ERROR_IO;
    }
 
    // Se reutilizan los bloques que el checkpoint ya tenía
    uint32_t reutilizados = n_viejo < n_nuevo ? n_viejo : n_nuevo;
    memcpy(nuevos, viejos, sizeof(uint32_t) * reutilizados);
 
    // Antes de modificar nada se buscan los bloques que faltan: si no hay espacio el volumen queda intacto
    if (n_nuevo > reutilizados) {
        t_fs_resultado r = buscar_bloques_libres(fs, n_nuevo - reutilizados, nuevos + reutilizados);
        if (r != FS_OK) {
            if (r == FS_ERROR_SIN_ESPACIO) {
                log_error(fs->logger, "## ERROR - Falta de espacio en FAT al intentar guardar: %s", nombre);
            }
            free(viejos);
            free(nuevos);
            return r;
        }
    }
 
    // Journaling: primero se arma el asiento con todas las modificaciones,
    // se escribe al journal + COMMIT, y recién después se aplican al FS.
    t_asiento* asiento = asiento_crear();
    bool ok = asiento != NULL;
 
    // OP_WRITE: contenido de cada bloque del checkpoint (relleno con ceros el último).
    uint8_t* buffer = ok ? malloc(fs->tam_bloque) : NULL;
    ok = ok && buffer != NULL;
    for (uint32_t i = 0; ok && i < n_nuevo; i++) {
        size_t offset   = (size_t) i * fs->tam_bloque;
        size_t restante = tamanio - offset;
        size_t a_copiar = restante < fs->tam_bloque ? restante : fs->tam_bloque;
        memset(buffer, 0, fs->tam_bloque);
        memcpy(buffer, (const uint8_t*) contenido + offset, a_copiar);
        asiento_agregar_write(asiento, nuevos[i], nombre, buffer);
    }
    free(buffer);
 
    // OP_FAT: enlace de la cadena nueva (último bloque como fin de cadena).
    for (uint32_t i = 0; ok && i < n_nuevo; i++) {
        uint32_t siguiente = (i + 1 < n_nuevo) ? nuevos[i + 1] : FS_BLOQUE_EOF;
        asiento_agregar_fat(asiento, nuevos[i], siguiente);
    }
    // OP_FAT: liberación de los bloques viejos que dejan de usarse.
    for (uint32_t i = reutilizados; ok && i < n_viejo; i++) {
        asiento_agregar_fat(asiento, viejos[i], FS_BLOQUE_LIBRE);
    }
 
    // OP_DIR: entrada del directorio actualizada.
    if (ok) {
        entrada.estado = FS_ENTRADA_OCUPADA;
        memset(entrada.nombre, 0, FS_NOMBRE_LEN);
        memcpy(entrada.nombre, nombre, strlen(nombre));
        entrada.tamanio        = tamanio;
        entrada.bloque_inicial = (n_nuevo > 0) ? nuevos[0] : FS_SIN_BLOQUES;
        asiento_agregar_dir(asiento, indice, &entrada);
    }
 
    // Paso 1: journal + COMMIT. Paso 2: aplicar al FS + APPLIED.
    ok = ok
      && journal_escribir_asiento(asiento)
      && asiento_aplicar(fs, asiento)
      && journal_marcar_applied(asiento);
 
    asiento_destroy(asiento);
    free(viejos);
    free(nuevos);
    return ok ? FS_OK : FS_ERROR_IO;
}

static t_fs_resultado cargar(t_filesystem* fs, const char* nombre, uint32_t max_bytes,
                             void** contenido, uint32_t* leidos, uint32_t* tamanio_total) {
    uint32_t indice, indice_libre;
    t_entrada_directorio entrada;

    t_busqueda busqueda = buscar_entrada(fs, nombre, &indice, &entrada, &indice_libre);
    if (busqueda == BUSQUEDA_ERROR)         return FS_ERROR_IO;
    if (busqueda == BUSQUEDA_NO_ENCONTRADA) return FS_ERROR_NO_EXISTE;

    uint32_t a_leer = entrada.tamanio < max_bytes ? entrada.tamanio : max_bytes;
    uint32_t n = bloques_necesarios(fs, a_leer);

    uint32_t* bloques = leer_cadena(fs, entrada.bloque_inicial, n);
    if (bloques == NULL) return FS_ERROR_IO;

    uint8_t* resultado = malloc(a_leer > 0 ? a_leer : 1);
    uint8_t* buffer    = malloc(fs->tam_bloque);
    bool ok = (resultado != NULL && buffer != NULL);

    for (uint32_t i = 0; i < n && ok; i++) {
        ok = bloque_leer(fs, nombre, bloques[i], buffer);
        if (ok) {
            size_t offset   = (size_t) i * fs->tam_bloque;
            size_t restante = a_leer - offset;
            memcpy(resultado + offset, buffer, restante < fs->tam_bloque ? restante : fs->tam_bloque);
        }
    }

    free(buffer);
    free(bloques);
    if (!ok) {
        free(resultado);
        return FS_ERROR_IO;
    }

    *contenido = resultado;
    *leidos    = a_leer;
    if (tamanio_total != NULL) *tamanio_total = entrada.tamanio;
    return FS_OK;
}

static t_fs_resultado eliminar(t_filesystem* fs, const char* nombre, uint32_t* tamanio) {
    uint32_t indice, indice_libre;
    t_entrada_directorio entrada;
 
    t_busqueda busqueda = buscar_entrada(fs, nombre, &indice, &entrada, &indice_libre);
    if (busqueda == BUSQUEDA_ERROR)         return FS_ERROR_IO;
    if (busqueda == BUSQUEDA_NO_ENCONTRADA) return FS_ERROR_NO_EXISTE;
 
    uint32_t n = bloques_necesarios(fs, entrada.tamanio);
    uint32_t* bloques = leer_cadena(fs, entrada.bloque_inicial, n);
    if (bloques == NULL) return FS_ERROR_IO;
 
    // Journaling: se arma el asiento (liberar cadena en FAT + marcar entrada de
    // directorio libre), se escribe al journal + COMMIT y recién se aplica al FS.
    t_asiento* asiento = asiento_crear();
    bool ok = asiento != NULL;
 
    // OP_FAT: cada bloque de la cadena se marca como libre.
    for (uint32_t i = 0; ok && i < n; i++) {
        asiento_agregar_fat(asiento, bloques[i], FS_BLOQUE_LIBRE);
    }
 
    // OP_DIR: la entrada del directorio queda libre.
    if (ok) {
        t_entrada_directorio libre;
        memset(&libre, 0, sizeof(libre));  // estado = FS_ENTRADA_LIBRE
        asiento_agregar_dir(asiento, indice, &libre);
    }
 
    ok = ok
      && journal_escribir_asiento(asiento)
      && asiento_aplicar(fs, asiento)
      && journal_marcar_applied(asiento);
 
    asiento_destroy(asiento);
    free(bloques);
 
    *tamanio = entrada.tamanio;
    return ok ? FS_OK : FS_ERROR_IO;
}

// Operaciones públicas

t_fs_resultado fs_guardar(t_filesystem* fs, const char* nombre, const void* contenido, uint32_t tamanio) {
    log_info(fs->logger, "## Solicitud Guardar Checkpoint: %s", nombre);
    if (!nombre_valido(nombre)) {
        log_error(fs->logger, "fs: nombre de checkpoint inválido (1 a %d caracteres)", FS_NOMBRE_LEN - 1);
        return FS_ERROR_NOMBRE_INVALIDO;
    }

    pthread_mutex_lock(&mutex_fs);
    t_fs_resultado resultado = guardar(fs, nombre, contenido, tamanio);
    pthread_mutex_unlock(&mutex_fs);

    if (resultado == FS_OK) {
        log_info(fs->logger, "## Guardado Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
    }
    return resultado;
}

t_fs_resultado fs_cargar(t_filesystem* fs, const char* nombre, uint32_t max_bytes,
                         void** contenido, uint32_t* leidos, uint32_t* tamanio_total) {
    log_info(fs->logger, "## Solicitud Cargar Checkpoint: %s", nombre);
    if (!nombre_valido(nombre)) {
        log_error(fs->logger, "fs: nombre de checkpoint inválido (1 a %d caracteres)", FS_NOMBRE_LEN - 1);
        return FS_ERROR_NOMBRE_INVALIDO;
    }

    pthread_mutex_lock(&mutex_fs);
    t_fs_resultado resultado = cargar(fs, nombre, max_bytes, contenido, leidos, tamanio_total);
    pthread_mutex_unlock(&mutex_fs);

    if (resultado == FS_OK) {
        log_info(fs->logger, "## Carga Checkpoint: %s - Tamaño: %u completada", nombre, *leidos);
    } else if (resultado == FS_ERROR_NO_EXISTE) {
        log_warning(fs->logger, "fs: el checkpoint %s no existe", nombre);
    }
    return resultado;
}

t_fs_resultado fs_eliminar(t_filesystem* fs, const char* nombre) {
    log_info(fs->logger, "## Solicitud Eliminacion Checkpoint: %s", nombre);
    if (!nombre_valido(nombre)) {
        log_error(fs->logger, "fs: nombre de checkpoint inválido (1 a %d caracteres)", FS_NOMBRE_LEN - 1);
        return FS_ERROR_NOMBRE_INVALIDO;
    }

    uint32_t tamanio = 0;
    pthread_mutex_lock(&mutex_fs);
    t_fs_resultado resultado = eliminar(fs, nombre, &tamanio);
    pthread_mutex_unlock(&mutex_fs);

    if (resultado == FS_OK) {
        log_info(fs->logger, "## Eliminacion Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
    } else if (resultado == FS_ERROR_NO_EXISTE) {
        log_warning(fs->logger, "fs: el checkpoint %s no existe", nombre);
    }
    return resultado;
}
bool fs_recuperar(t_filesystem* fs) {
    t_list* asientos = journal_leer_asientos();
    bool ok = true;

    pthread_mutex_lock(&mutex_fs);
    for (int i = 0; ok && i < list_size(asientos); i++) {
        t_asiento* a = list_get(asientos, i);

        // Sin commit, o con commit y applied: se descarta
        if (!a->commit || a->applied) {
            log_info(fs->logger, "## Recuperación - Asiento: %u - DESCARTADO", a->id);
            continue;
        }
        if (a->corrupto) {
            log_error(fs->logger, "fs: el asiento %u tiene COMMIT pero no se pudo interpretar, no se re-aplica", a->id);
            log_info(fs->logger, "## Recuperación - Asiento: %u - DESCARTADO", a->id);
            continue;
        }
        // Con commit y sin applied: se re-aplica completo (idempotente)
        ok = asiento_aplicar(fs, a) && journal_marcar_applied(a);
        if (ok) {
            log_info(fs->logger, "## Recuperación - Asiento: %u - APLICADO", a->id);
        } else {
            log_error(fs->logger, "fs: no se pudo re-aplicar el asiento %u", a->id);
        }
    }
    pthread_mutex_unlock(&mutex_fs);

    for (int i = 0; i < list_size(asientos); i++) {
        asiento_destroy(list_get(asientos, i));
    }
    list_destroy(asientos);
    return ok;
}
t_list* fs_listar_directorio(t_filesystem* fs) {
    t_list* entradas = list_create();

    pthread_mutex_lock(&mutex_fs);
    for (uint32_t i = 0; i < fs->cant_entradas_dir; i++) {
        t_entrada_directorio actual;
        if (!directorio_leer(fs, i, &actual)) break;
        if (actual.estado == FS_ENTRADA_OCUPADA) {
            t_entrada_directorio* copia = malloc(sizeof(t_entrada_directorio));
            *copia = actual;
            list_add(entradas, copia);
        }
    }
    pthread_mutex_unlock(&mutex_fs);

    return entradas;
}

bool fs_leer_superbloque(t_filesystem* fs, t_superbloque* destino) {
    pthread_mutex_lock(&mutex_fs);
    esperar_acceso(fs);
    bool ok = leer_de(fs, offset_de_bloque(fs, fs->bloque_superbloque), destino, sizeof(t_superbloque));
    pthread_mutex_unlock(&mutex_fs);
    return ok;
}
