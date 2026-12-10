#ifndef JOURNAL_H_
#define JOURNAL_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/log.h>
#include <commons/config.h>
#include <commons/collections/list.h>
#include "fs_estructuras.h"

// Tipo de cada modificación que compone un asiento.
typedef enum {
    OP_DIR,     // escribir una entrada del directorio
    OP_FAT,     // escribir una entrada de la FAT
    OP_WRITE    // escribir un bloque de datos completo
} t_tipo_op;

// Una modificación concreta dentro de un asiento. Guarda el contenido FINAL
// que debe quedar en el destino (idempotente: re-aplicar da el mismo resultado).
typedef struct {
    t_tipo_op tipo;
    uint32_t  indice;                 // OP_DIR/OP_FAT: nro de entrada | OP_WRITE: nro de bloque

    t_entrada_directorio entrada;     // OP_DIR
    uint32_t  valor_fat;              // OP_FAT
    void*     contenido;              // OP_WRITE: malloc de tam_bloque bytes
    char      nombre[FS_NOMBRE_LEN];  // OP_WRITE: nombre del checkpoint (para el log de acceso)
} t_modificacion;

typedef struct {
    uint32_t id;
    t_list*  modificaciones;          // lista de t_modificacion*
        // Solo para recuperación (journal_leer_asientos)
    bool     commit;                  // tiene marca RECORD_COMMITED
    bool     applied;                 // tiene marca RECORD_APPLIED
    bool     corrupto;                // alguna modificación no se pudo interpretar
} t_asiento;

// Monta el journal: abre (append) el archivo de texto dentro de PATH_STORAGE y
// lee RETARDO_COMMIT. tam_bloque se usa para volcar el contenido de OP_WRITE.
bool journal_iniciar(uint32_t tam_bloque, t_config* config, t_log* logger);
void journal_destroy(void);

// Borra el journal de PATH_STORAGE (si existe). Se usa al formatear el volumen: sus asientos
// describen el volumen anterior y no se deben re-aplicar. Se llama antes de journal_iniciar.
bool journal_descartar(t_config* config, t_log* logger);

// Asientos
t_asiento* asiento_crear(void);
void       asiento_destroy(t_asiento* asiento);

void asiento_agregar_dir  (t_asiento* a, uint32_t indice, const t_entrada_directorio* entrada);
void asiento_agregar_fat  (t_asiento* a, uint32_t indice, uint32_t valor);
void asiento_agregar_write(t_asiento* a, uint32_t nro_bloque, const char* nombre, const void* contenido);

// Paso 1: escribe RECORD_STARTED + todas las modificaciones, espera RETARDO_COMMIT
// y agrega RECORD_COMMITED. Garantiza persistencia con fflush + fsync.
bool journal_escribir_asiento(t_asiento* a);

// Marca el asiento como aplicado (RECORD_APPLIED). Se llama después de aplicar
// efectivamente las modificaciones al filesystem.
bool journal_marcar_applied(t_asiento* a);
// Recuperación: lee el journal completo y devuelve sus asientos en orden
// cronológico (lista de t_asiento*), con sus marcas commit/applied.
// Se llama después de journal_iniciar.
t_list* journal_leer_asientos(void);
#endif
