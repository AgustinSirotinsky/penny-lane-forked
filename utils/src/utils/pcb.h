#ifndef UTILS_PCB_H_
#define UTILS_PCB_H_

#include <stdint.h>
#include <stdbool.h>

/*
 * Registros del Core (t_registros_core)
 * Exactamente 14 registros de 32 bits (4 bytes cada uno, unsigned).
 * Tamaño total: 14 * 4 = 56 bytes.
 */
typedef struct __attribute__((packed)) {
    uint32_t pc;   // Program Counter
    uint32_t p0;   // Dirección lógica
    uint32_t p1;   // Dirección lógica
    uint32_t p2;   // Dirección lógica
    uint32_t p3;   // Dirección lógica
    uint32_t p4;   // Dirección lógica
    uint32_t p5;   // Dirección lógica
    uint32_t ax;   // Registro numérico de propósito general
    uint32_t bx;   // Registro numérico de propósito general
    uint32_t cx;   // Registro numérico de propósito general
    uint32_t dx;   // Registro numérico de propósito general
    uint32_t e1;   // Operando de instrucción de entrenamiento
    uint32_t e2;   // Operando de instrucción de entrenamiento
    uint32_t e3;   // Operando de instrucción de entrenamiento
} t_registros_core;

/*
 * Contexto de Ejecución (t_contexto_ejecucion)
 * Estructura mínima que viaja por la red entre Planificador y Core.
 * Ocupa exactamente 60 bytes en formato binario (4 bytes JID + 56 bytes Registros).
 */
typedef struct __attribute__((packed)) {
    uint32_t jid;
    t_registros_core registros;
} t_contexto_ejecucion;

/*
 * Estados del Job
 */
typedef enum {
    ESTADO_NEW,
    ESTADO_READY,
    ESTADO_EXEC,
    ESTADO_BLOCKED,
    ESTADO_EXIT
} t_estado_job;

/*
 * Process Control Block (t_pcb)
 * Estructura administrativa que reside en el Planificador.
 */
typedef struct {
    uint32_t jid;
    t_estado_job estado;
    t_registros_core registros;
    char* path_script;

    // Métricas para Planificación Corto Plazo (HRRN / RR / FIFO)
    int64_t tiempo_llegada_ready;
    int64_t tiempo_espera_ready_total;
    double estimacion_rafaga;
    int64_t tiempo_inicio_ejecucion;
    int64_t rafaga_anterior;

    // Métricas y Estadísticas obligatorias al finalizar el Job
    int64_t tiempo_creacion;
    int64_t tiempo_fin;
    int64_t tiempo_espera_new_total;
    uint32_t memoria_dinamica_actual;
    uint32_t max_memoria_dinamica;
    uint32_t cant_syscalls;
    uint32_t cant_page_faults;
    uint32_t transiciones_ready_exec;
    uint32_t max_memoria_dinamica;
} t_pcb;

// Verificaciones estáticas de tamaño binario en tiempo de compilación
_Static_assert(sizeof(t_registros_core) == 56, "t_registros_core debe ocupar exactamente 56 bytes");
_Static_assert(sizeof(t_contexto_ejecucion) == 60, "t_contexto_ejecucion debe ocupar exactamente 60 bytes");

// --- Ciclo de Vida del PCB ---
t_pcb* pcb_create(uint32_t jid, const char* path_script, double estimacion_inicial);
void   pcb_destroy(t_pcb* pcb);

// --- Funciones de Contexto y Conversión ---
t_contexto_ejecucion* pcb_extraer_contexto(const t_pcb* pcb);
void                  pcb_actualizar_contexto(t_pcb* pcb, const t_contexto_ejecucion* contexto);
void                  contexto_destroy(t_contexto_ejecucion* contexto);

// --- Serialización y Deserialización del Contexto de Ejecución ---
void*                 serializar_contexto(const t_contexto_ejecucion* contexto, uint32_t* stream_size);
t_contexto_ejecucion* deserializar_contexto(const void* stream);

/*
 * Motivos de Desalojo de un Job desde el Core
 */
typedef enum {
    MOTIVO_EXIT,
    MOTIVO_QUANTUM,
    MOTIVO_PAGE_FAULT,
    MOTIVO_SYSCALL
} t_motivo_desalojo;

// --- Serialización y Deserialización de Desalojo ---
void*                 serializar_desalojo(const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t* stream_size);
t_contexto_ejecucion* deserializar_desalojo(const void* stream, t_motivo_desalojo* motivo);
void*                 serializar_desalojo_con_parametro(const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t parametro, uint32_t* stream_size);
bool                  deserializar_desalojo_parametro(const void* stream, uint32_t size, uint32_t* parametro);

#endif /* UTILS_PCB_H_ */
