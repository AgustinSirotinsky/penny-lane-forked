#ifndef FS_H_
#define FS_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/config.h>
#include <commons/log.h>
#include <commons/collections/list.h>
#include "fs_estructuras.h"


// Descriptor en memoria del filesystem montado. Se arma a partir de la config y del contenido del archivo del volumen.
typedef struct {
    // --- Parámetros de formato (vienen de la config / superbloque) ---
    uint32_t tam_bloque;            // bytes por bloque
    uint32_t cant_bloques;          // cantidad total de bloques del FS
    uint32_t bloques_directorio;    // cantidad de bloques que ocupa el directorio
    uint32_t retardo_acceso;        // RETARDO_ACCESO_BLOQUE en milisegundos

    // --- Layout calculado (números de bloque donde empieza cada región) ---
    uint32_t bloque_superbloque;    // siempre 0
    uint32_t bloque_fat;            // primer bloque de la FAT (1)
    uint32_t bloques_fat;           // cantidad de bloques que ocupa la FAT
    uint32_t bloque_directorio;     // primer bloque del directorio
    uint32_t bloque_datos;          // primer bloque de datos
    uint32_t cant_bloques_datos;    // cantidad de bloques de datos disponibles
    uint32_t cant_entradas_dir;     // cantidad de entradas que entran en el directorio

    // --- Acceso al archivo del volumen ---
    char*  path_volumen;            // ruta del archivo real en el SO anfitrión
    FILE*  archivo;                 // handle abierto en modo "r+b"
    size_t tam_volumen;             // tam_bloque * cant_bloques

    t_log* logger;                  // logger del Storage (no se libera acá)
} t_filesystem;

// Resultado de las operaciones sobre checkpoints
typedef enum {
    FS_OK,
    FS_ERROR_NO_EXISTE,
    FS_ERROR_SIN_ESPACIO,
    FS_ERROR_DIRECTORIO_LLENO,
    FS_ERROR_NOMBRE_INVALIDO,
    FS_ERROR_IO
} t_fs_resultado;

// Para fs_cargar: leer el checkpoint completo
#define FS_CARGAR_TODO UINT32_MAX


// Monta el filesystem
t_filesystem* fs_iniciar(t_config* config, t_log* logger);

// Desmonta el filesystem
void fs_destroy(t_filesystem* fs);

// Guarda un checkpoint: si no existe lo crea, si existe reemplaza su contenido
t_fs_resultado fs_guardar(t_filesystem* fs, const char* nombre, const void* contenido, uint32_t tamanio);

// Lee hasta max_bytes del checkpoint. El contenido se devuelve con malloc
t_fs_resultado fs_cargar(t_filesystem* fs, const char* nombre, uint32_t max_bytes,
                         void** contenido, uint32_t* leidos, uint32_t* tamanio_total);

// Elimina el checkpoint y libera sus bloques en la FAT
t_fs_resultado fs_eliminar(t_filesystem* fs, const char* nombre);

// Recuperación al iniciar: recorre el journal y re-aplica los asientos con COMMIT sin APPLIED
bool fs_recuperar(t_filesystem* fs);

// Lista con copias de las entradas ocupadas del directorio
t_list* fs_listar_directorio(t_filesystem* fs);

// Lee el superbloque en bloque 0.
bool fs_leer_superbloque(t_filesystem* fs, t_superbloque* destino);

#endif
