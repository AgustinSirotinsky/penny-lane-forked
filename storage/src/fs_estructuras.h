#ifndef FS_ESTRUCTURAS_H_
#define FS_ESTRUCTURAS_H_

#include <stdint.h>


#define FS_MAGIC          "FAT32_TRAIN"  
#define FS_MAGIC_LEN      11             
#define FS_NOMBRE_LEN     23             

#define FS_BLOQUE_LIBRE       0x00000000u  
#define FS_BLOQUE_EOF         0x0FFFFFFFu  
#define FS_BLOQUE_RESERVADO   0x0FFFFFFEu  
#define FS_MASCARA_BLOQUE     0x0FFFFFFFu  

// Estados 
#define FS_ENTRADA_LIBRE      0  
#define FS_ENTRADA_OCUPADA    

typedef struct __attribute__((packed)) {
    char     firma[FS_MAGIC_LEN];   
    uint32_t tam_bloque;            
    uint32_t cant_bloques;          
    uint32_t bloques_directorio;    
} t_superbloque;

typedef struct __attribute__((packed)) {
    uint8_t  estado;                 
    char     nombre[FS_NOMBRE_LEN]; 
    uint32_t tamanio;              
    uint32_t bloque_inicial;      
} t_entrada_directorio;

// Tamaños esperados en disco 
#define FS_SUPERBLOQUE_DATOS_SIZE  23  // 11 + 4 + 4 + 4
#define FS_ENTRADA_DIR_SIZE        32  // 1 + 23 + 4 + 4
#define FS_ENTRADA_FAT_SIZE         (sizeof(uint32_t))  // 4

// Si padding no encaja con el establecido tira error
_Static_assert(sizeof(t_superbloque) == FS_SUPERBLOQUE_DATOS_SIZE,
               "t_superbloque debe ocupar exactamente 23 bytes");
_Static_assert(sizeof(t_entrada_directorio) == FS_ENTRADA_DIR_SIZE,
               "t_entrada_directorio debe ocupar exactamente 32 bytes");

#endif 
