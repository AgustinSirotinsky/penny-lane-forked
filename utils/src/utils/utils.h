#ifndef UTILS_H_
#define UTILS_H_

#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>
#include <commons/string.h>
#include <commons/log.h>
#include <commons/config.h>
#include <sys/socket.h>
#include <netdb.h>
#include <commons/collections/list.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>
#include <errno.h>
#include <readline/readline.h>
#include "pcb.h"

// Códigos de operación del protocolo. Compartido entre todos los módulos.
// Cada integrante agrega los que necesite.
typedef enum {
    ERROR,
    MENSAJE,
    PAQUETE,
    DESPACHO_JOB,
    DESALOJO_JOB,
    INTERRUPCION,

    // Placa <-> Core / Planificador (Base e Instrucciones)
    // CREACION_JOB,
    FETCH_INSTRUCCION,
    RESPUESTA_INSTRUCCION,
    CREACION_JOB,

    //  Placa <-> Planificador / Core 
    // FETCH_INSTRUCCION,
    // RESPUESTA_INSTRUCCION,
    // CREACION_JOB,
    PLACA_CARGA_PAGINA,
    PLACA_DESLOCKEO_PAGINAS,
    PLACA_FINALIZAR_JOB,
    
    // Interfaz Placa-Core / Placa-Planificador (Memoria y Paginación)
    PLACA_ASIGNAR_ESPACIO,
    PLACA_RESPUESTA_ASIGNAR,
    PLACA_LIBERAR_ESPACIO,
    PLACA_RESPUESTA_LIBERAR,
    PLACA_OBTENER_MARCO,
    PLACA_RESPUESTA_MARCO,
    // PLACA_CARGA_PAGINA,
    PLACA_RESPUESTA_CARGA,
    PLACA_LEER_MEMORIA,
    PLACA_RESPUESTA_LEER,
    PLACA_ESCRIBIR_MEMORIA,
    PLACA_RESPUESTA_ESCRIBIR,
    // PLACA_DESLOCKEO_PAGINAS,
    PLACA_RESPUESTA_DESLOCKEO,
    PLACA_OBTENER_TAM_PAGINA,
    PLACA_RESPUESTA_TAM_PAGINA,
    // PLACA_FINALIZAR_JOB,

    // Códigos de estado / control
    OPERACION_OK,
    OPERACION_ERROR,
    PAGE_FAULT_DETECTADO,

    // Storage <-> Planificador
    STORAGE_GUARDAR_CHECKPOINT,
    STORAGE_CARGAR_CHECKPOINT,
    STORAGE_ELIMINAR_CHECKPOINT,

    // Syscalls bloqueantes Core -> Planificador
    SYSCALL_BLOQUEANTE,
    SYSCALL_NO_BLOQUEANTE,
    SYSCALL_RESPUESTA,

    // Respuestas Storage -> Planificador
    STORAGE_RESPUESTA_GUARDAR,
    STORAGE_RESPUESTA_ELIMINAR,
    STORAGE_RESPUESTA_CARGAR
} op_code;

// Estructura utilitaria para rangos de direcciones físicas traducidas
typedef struct __attribute__((packed)) {
    uint32_t direccion_fisica;
    uint32_t tamanio;
} t_rango_direccion_fisica;

typedef enum {
    SYSCALL_TIPO_LOAD_BATCH = 1,
    SYSCALL_TIPO_LABEL,
    SYSCALL_TIPO_REPORT,
    SYSCALL_TIPO_INIT_JOB,
    SYSCALL_TIPO_ALLOC,
    SYSCALL_TIPO_FREE,
    SYSCALL_TIPO_SAVE_CHECKPOINT,
    SYSCALL_TIPO_LOAD_CHECKPOINT,
    SYSCALL_TIPO_DELETE_CHECKPOINT
} t_syscall_tipo;

// Identificador del módulo que se conecta (se envía en el handshake).
typedef enum {
    PLANIFICADOR,
    PLACA,
    STORAGE,
    CORE
} t_modulo;

// --- Serialización ---
typedef struct {
    int size;
    void* stream;
} t_buffer;

// Identificador de Syscall enviada dentro de MOTIVO_SYSCALL
typedef enum {
    SYSCALL_INIT_JOB,
    SYSCALL_EXIT,
    SYSCALL_ALLOC,
    SYSCALL_FREE,
    SYSCALL_LOAD_BATCH,
    SYSCALL_LABEL,
    SYSCALL_REPORT,
    SYSCALL_SAVE_CHECKPOINT,
    SYSCALL_LOAD_CHECKPOINT,
    SYSCALL_DELETE_CHECKPOINT
} t_tipo_syscall;

typedef struct {
    op_code codigo_operacion;
    t_buffer* buffer;
} t_paquete;

// --- Config / logger ---
t_config* iniciar_config(char* archivo);

// --- Sockets ---
int  crear_conexion(char* ip, char* puerto, t_log* logger);
int  iniciar_servidor(char* puerto, t_log* un_log, char* mensaje_server);
int  esperar_cliente(int socket_servidor, t_log* un_log, char* mensaje);
void liberar_conexion(int socket_conexion);

// --- Handshake ---
void    enviar_handshake(int socket_conexion, t_modulo tipo);
int32_t handshake_servidor_id(int socket_conexion, int32_t id);

// --- Paquetes ---
t_paquete* crear_paquete(void);
void       agregar_a_paquete(t_paquete* paquete, void* valor, int tamanio);
void       enviar_paquete(t_paquete* paquete, int socket_cliente);
void       eliminar_paquete(t_paquete* paquete);
void       enviar_mensaje(char* mensaje, int socket_cliente);
void*      serializar_paquete(t_paquete* paquete, int bytes);

// --- Recepción ---
t_buffer* recibir_buffer(int socket_cliente);
void      eliminar_buffer(t_buffer* buffer);

// --- Despacho y Desalojo ---
void enviar_despacho_job(int socket_core, const t_contexto_ejecucion* contexto);
void enviar_desalojo_job(int socket_planificador, const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo);
void enviar_desalojo_job_con_parametro(int socket_planificador, const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t parametro);

// --- Fetch e Instrucciones ---
void    enviar_fetch_instruccion(int socket_placa, uint32_t jid, uint32_t pc);
bool    deserializar_fetch_instruccion(const void* stream, uint32_t size, uint32_t* jid, uint32_t* pc);
void    enviar_respuesta_instruccion(int socket_core, const char* instruccion);
char*   recibir_respuesta_instruccion(int socket);

// --- Creación de Job en Placa ---
void    enviar_creacion_job(int socket_placa, uint32_t jid, const char* path_script);
bool    deserializar_creacion_job(const void* stream, uint32_t size, uint32_t* jid, char** path_script);

// --- Interrupciones ---
void    enviar_interrupcion(int socket_core, uint32_t jid);
bool    deserializar_interrupcion(const void* stream, uint32_t size, uint32_t* jid);

// --- Helpers de Serialización / Deserialización Primitiva ---
void buffer_empaquetar_uint32(t_buffer* buffer, uint32_t valor);
bool buffer_desempaquetar_uint32(const void* stream, uint32_t size, uint32_t* offset, uint32_t* valor);

void buffer_empaquetar_int32(t_buffer* buffer, int32_t valor);
bool buffer_desempaquetar_int32(const void* stream, uint32_t size, uint32_t* offset, int32_t* valor);

void buffer_empaquetar_string(t_buffer* buffer, const char* str);
bool buffer_desempaquetar_string(const void* stream, uint32_t size, uint32_t* offset, char** str);

void buffer_empaquetar_bytes(t_buffer* buffer, const void* datos, uint32_t tamanio);
bool buffer_desempaquetar_bytes(const void* stream, uint32_t size, uint32_t* offset, void* destino, uint32_t tamanio);
bool buffer_desempaquetar_bytes_alloc(const void* stream, uint32_t size, uint32_t* offset, void** destino, uint32_t tamanio);

// --- Protocolo Placa ---
void    enviar_placa_asignar_espacio(int socket, uint32_t jid, uint32_t tamanio);
bool    deserializar_placa_asignar_espacio(const void* stream, uint32_t size, uint32_t* jid, uint32_t* tamanio);
void    enviar_placa_respuesta_asignar(int socket, uint32_t direccion_logica);
bool    deserializar_placa_respuesta_asignar(const void* stream, uint32_t size, uint32_t* direccion_logica);

void    enviar_placa_liberar_espacio(int socket, uint32_t jid, uint32_t direccion_logica);
bool    deserializar_placa_liberar_espacio(const void* stream, uint32_t size, uint32_t* jid, uint32_t* direccion_logica);
void    enviar_placa_respuesta_liberar(int socket, int32_t status);
bool    deserializar_placa_respuesta_liberar(const void* stream, uint32_t size, int32_t* status);

void    enviar_placa_obtener_marco(int socket, uint32_t jid, uint32_t nro_pagina);
bool    deserializar_placa_obtener_marco(const void* stream, uint32_t size, uint32_t* jid, uint32_t* nro_pagina);
void    enviar_placa_respuesta_marco(int socket, int32_t nro_marco);
bool    deserializar_placa_respuesta_marco(const void* stream, uint32_t size, int32_t* nro_marco);

void    enviar_placa_carga_pagina(int socket, uint32_t jid, uint32_t nro_pagina);
bool    deserializar_placa_carga_pagina(const void* stream, uint32_t size, uint32_t* jid, uint32_t* nro_pagina);
void    enviar_placa_respuesta_carga(int socket, int32_t status);
bool    deserializar_placa_respuesta_carga(const void* stream, uint32_t size, int32_t* status);

void    enviar_placa_leer_memoria(int socket, uint32_t jid, uint32_t dir_fisica, uint32_t tamanio);
bool    deserializar_placa_leer_memoria(const void* stream, uint32_t size, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio);
void    enviar_placa_respuesta_leer(int socket, const void* datos, uint32_t tamanio);
bool    deserializar_placa_respuesta_leer(const void* stream, uint32_t size, void** datos, uint32_t* tamanio);

void    enviar_placa_escribir_memoria(int socket, uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, const void* datos);
bool    deserializar_placa_escribir_memoria(const void* stream, uint32_t size, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio, void** datos);
void    enviar_placa_respuesta_escribir(int socket, int32_t status);
bool    deserializar_placa_respuesta_escribir(const void* stream, uint32_t size, int32_t* status);

void    enviar_placa_deslockeo_paginas(int socket, uint32_t jid);
bool    deserializar_placa_deslockeo_paginas(const void* stream, uint32_t size, uint32_t* jid);
void    enviar_placa_respuesta_deslockeo(int socket, int32_t status);
bool    deserializar_placa_respuesta_deslockeo(const void* stream, uint32_t size, int32_t* status);

void    enviar_placa_obtener_tam_pagina(int socket);
void    enviar_placa_respuesta_tam_pagina(int socket, uint32_t tam_pagina);
bool    deserializar_placa_respuesta_tam_pagina(const void* stream, uint32_t size, uint32_t* tam_pagina);

// Resultado de Eliminar/Cargar un checkpoint que el Storage devuelve al Planificador
typedef enum {
    STORAGE_OK        = 0,  // operación realizada
    STORAGE_NO_EXISTE = 1,  // el checkpoint no existe
    STORAGE_ERROR     = 2   // error de I/O en el volumen
} t_storage_status;

// --- Protocolo Storage ---
void    enviar_storage_guardar_checkpoint(int socket, const char* nombre, const void* contenido, uint32_t tamanio);
bool    deserializar_storage_guardar_checkpoint(const void* stream, uint32_t size, char** nombre, void** contenido, uint32_t* tamanio);
void    enviar_storage_respuesta_guardar(int socket, int32_t status);
bool    deserializar_storage_respuesta_guardar(const void* stream, uint32_t size, int32_t* status);
void    enviar_storage_eliminar_checkpoint(int socket, const char* nombre);
bool    deserializar_storage_eliminar_checkpoint(const void* stream, uint32_t size, char** nombre);
void    enviar_storage_respuesta_eliminar(int socket, int32_t status);
bool    deserializar_storage_respuesta_eliminar(const void* stream, uint32_t size, int32_t* status);
void    enviar_storage_cargar_checkpoint(int socket, const char* nombre);
bool    deserializar_storage_cargar_checkpoint(const void* stream, uint32_t size, char** nombre);
void    enviar_storage_respuesta_cargar(int socket, int32_t status, const void* contenido, uint32_t tamanio);
bool    deserializar_storage_respuesta_cargar(const void* stream, uint32_t size, int32_t* status, void** contenido, uint32_t* tamanio);

void    enviar_placa_finalizar_job(int socket, uint32_t jid);
bool    deserializar_placa_finalizar_job(const void* stream, uint32_t size, uint32_t* jid);

// --- Protocolo Syscalls Bloqueantes Core <-> Planificador ---
void    enviar_syscall_bloqueante(int socket_planificador,
                                  t_syscall_tipo tipo,
                                  const t_contexto_ejecucion* contexto,
                                  const char* nombre,
                                  uint32_t tamanio,
                                  const t_rango_direccion_fisica* rangos,
                                  uint32_t cant_rangos);
bool    deserializar_syscall_bloqueante(const void* stream,
                                        uint32_t size,
                                        t_syscall_tipo* tipo_out,
                                        t_contexto_ejecucion* contexto_out,
                                        char** nombre_out,
                                        uint32_t* tamanio_out,
                                        t_rango_direccion_fisica** rangos_out,
                                        uint32_t* cant_rangos_out);

#endif
