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
    FETCH_INSTRUCCION,
    RESPUESTA_INSTRUCCION,
    INTERRUPCION,
    CREACION_JOB

    //  Placa <-> Planificador / Core 
    FETCH_INSTRUCCION,
    RESPUESTA_INSTRUCCION,
    CREACION_JOB,
    PLACA_CARGA_PAGINA,
    PLACA_DESLOCKEO_PAGINAS,
    PLACA_FINALIZAR_JOB,
    
    // Storage <-> Planificador 
    STORAGE_GUARDAR_CHECKPOINT,
    STORAGE_CARGAR_CHECKPOINT,
    STORAGE_ELIMINAR_CHECKPOINT

} op_code;

// Identificador del módulo que se conecta (se envía en el handshake).
typedef enum {
    PLANIFICADOR,
    PLACA,
    STORAGE,
    CORE
} t_modulo;

// Estrcutura utilitaria para rangos de direcciones físicas que el Core le traduce al Planificador
typedef struct __attribute__((packed)) {
    uint32_t direccion_fisica;
    uint32_t tamanio;
} t_rango_direccion_fisica;

// --- Serialización ---
typedef struct {
    int size;
    void* stream;
} t_buffer;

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

#endif
