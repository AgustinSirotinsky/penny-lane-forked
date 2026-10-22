#include "fs.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <commons/string.h>

// Redondeo hacia arriba de una división entera (ceil(a / b)) sin floats.
static uint32_t div_techo(uint32_t a, uint32_t b) {
    return (a + b - 1) / b;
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
        !config_has_property(config, "PATH_STORAGE")) {
        log_error(fs->logger, "fs: faltan claves de config "
                  "(se requieren TAM_BLOQUE, CANT_BLOQUES, BLOQUES_DIRECTORIO, PATH_STORAGE)");
        return false;
    }

    fs->tam_bloque         = (uint32_t) config_get_int_value(config, "TAM_BLOQUE");
    fs->cant_bloques       = (uint32_t) config_get_int_value(config, "CANT_BLOQUES");
    fs->bloques_directorio = (uint32_t) config_get_int_value(config, "BLOQUES_DIRECTORIO");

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

// Compara el superbloque del volumen existente con los valores del config.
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
        if (!superbloque_coincide_con_config(fs)) {   // <-- nuevo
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

// Accesores de bajo nivel

bool fs_leer_bloque(t_filesystem* fs, uint32_t nro_bloque, void* destino) {
    if (nro_bloque >= fs->cant_bloques) {
        log_error(fs->logger, "fs: lectura de bloque fuera de rango (%u >= %u)",
                  nro_bloque, fs->cant_bloques);
        return false;
    }
    return leer_de(fs, offset_de_bloque(fs, nro_bloque), destino, fs->tam_bloque);
}

bool fs_escribir_bloque(t_filesystem* fs, uint32_t nro_bloque, const void* origen) {
    if (nro_bloque >= fs->cant_bloques) {
        log_error(fs->logger, "fs: escritura de bloque fuera de rango (%u >= %u)",
                  nro_bloque, fs->cant_bloques);
        return false;
    }
    return escribir_en(fs, offset_de_bloque(fs, nro_bloque), origen, fs->tam_bloque);
}

uint32_t fs_fat_leer(t_filesystem* fs, uint32_t indice) {
    if (indice >= fs->cant_bloques) {
        log_error(fs->logger, "fs: FAT índice fuera de rango (%u >= %u)", indice, fs->cant_bloques);
        return FS_BLOQUE_RESERVADO;  // valor seguro: nunca se considera libre
    }
    uint32_t valor = FS_BLOQUE_LIBRE;
    leer_de(fs, offset_entrada_fat(fs, indice), &valor, FS_ENTRADA_FAT_SIZE);
    return valor;
}

bool fs_fat_escribir(t_filesystem* fs, uint32_t indice, uint32_t valor) {
    if (indice >= fs->cant_bloques) {
        log_error(fs->logger, "fs: FAT índice fuera de rango (%u >= %u)", indice, fs->cant_bloques);
        return false;
    }
    return escribir_en(fs, offset_entrada_fat(fs, indice), &valor, FS_ENTRADA_FAT_SIZE);
}

bool fs_directorio_leer(t_filesystem* fs, uint32_t indice, t_entrada_directorio* destino) {
    if (indice >= fs->cant_entradas_dir) {
        log_error(fs->logger, "fs: directorio índice fuera de rango (%u >= %u)",
                  indice, fs->cant_entradas_dir);
        return false;
    }
    return leer_de(fs, offset_entrada_dir(fs, indice), destino, FS_ENTRADA_DIR_SIZE);
}

bool fs_directorio_escribir(t_filesystem* fs, uint32_t indice, const t_entrada_directorio* origen) {
    if (indice >= fs->cant_entradas_dir) {
        log_error(fs->logger, "fs: directorio índice fuera de rango (%u >= %u)",
                  indice, fs->cant_entradas_dir);
        return false;
    }
    return escribir_en(fs, offset_entrada_dir(fs, indice), origen, FS_ENTRADA_DIR_SIZE);
}

bool fs_leer_superbloque(t_filesystem* fs, t_superbloque* destino) {
    return leer_de(fs, offset_de_bloque(fs, fs->bloque_superbloque), destino, sizeof(t_superbloque));
}
