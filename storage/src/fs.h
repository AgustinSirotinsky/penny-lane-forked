#ifndef FS_H_
#define FS_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/config.h>
#include <commons/log.h>
#include "fs_estructuras.h"


// Descriptor en memoria del filesystem montado. Se arma a partir de la config y del contenido del archivo del volumen.
typedef struct {
    // --- Parámetros de formato (vienen de la config / superbloque) ---
    uint32_t tam_bloque;            // bytes por bloque
    uint32_t cant_bloques;          // cantidad total de bloques del FS
    uint32_t bloques_directorio;    // cantidad de bloques que ocupa el directorio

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


// Monta el filesystem 
t_filesystem* fs_iniciar(t_config* config, t_log* logger);

// Desmonta el filesystemy 
void fs_destroy(t_filesystem* fs);

// Formatea el volumen en fs->archivo 
bool fs_formatear(t_filesystem* fs);


// Lee / escribe un bloque de datos completo (tam_bloque bytes) por número de
// bloque absoluto. 
bool fs_leer_bloque(t_filesystem* fs, uint32_t nro_bloque, void* destino);
bool fs_escribir_bloque(t_filesystem* fs, uint32_t nro_bloque, const void* origen);

// Lee / escribe una entrada de la FAT (por índice = número de bloque).
uint32_t fs_fat_leer(t_filesystem* fs, uint32_t indice);
bool     fs_fat_escribir(t_filesystem* fs, uint32_t indice, uint32_t valor);

// Lee / escribe una entrada del directorio por índice.
bool fs_directorio_leer(t_filesystem* fs, uint32_t indice, t_entrada_directorio* destino);
bool fs_directorio_escribir(t_filesystem* fs, uint32_t indice, const t_entrada_directorio* origen);

// Lee el superbloque en bloque 0.
bool fs_leer_superbloque(t_filesystem* fs, t_superbloque* destino);

#endif 
