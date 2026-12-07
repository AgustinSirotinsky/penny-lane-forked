#ifndef CORE_UTILS_H_
#define CORE_UTILS_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <ctype.h>
#include <string.h>
#include <commons/config.h>
#include <commons/log.h>
#include <utils/utils.h>
#include "mmu.h"

// --- Configuración MMU y Estado Global ---
void     core_set_tam_pagina(uint32_t tam);
uint32_t core_get_tam_pagina(void);
void     core_set_ultima_pagina_fallida(uint32_t pag);
uint32_t core_get_ultima_pagina_fallida(void);
void     core_set_socket_planificador(int socket);

// --- Validación y Logger ---
bool es_numero_valido(const char* str);
t_log* iniciar_core_logger(char* id_core, char* log_level);

// --- Conexiones de Red ---
int conectar_a_planificador(t_config* config, t_log* logger);
int conectar_a_placa(t_config* config, t_log* logger);
bool core_solicitar_tam_pagina_placa(int socket_placa, t_log* logger);
void enviar_paquete_prueba(int socket_destino, char* id_core, char* nombre_destino, t_log* logger);

// --- Registros y Operandos ---
bool core_leer_registro(const t_registros_core* regs, const char* nombre_reg, uint32_t* valor_out);
bool core_escribir_registro(t_registros_core* regs, const char* nombre_reg, uint32_t valor);
bool core_obtener_valor_operando(const t_registros_core* regs, const char* operando, uint32_t* valor_out);

// --- Ejecución de Instrucciones ---
typedef enum {
    CORE_RESULT_CONTINUAR,
    CORE_RESULT_EXIT,
    CORE_RESULT_PAGE_FAULT,
    CORE_RESULT_ERROR,
    CORE_RESULT_SYSCALL_BLOCKED
} t_core_resultado_instruccion;

t_core_resultado_instruccion core_ejecutar_instruccion(t_contexto_ejecucion* contexto,
                                                     const char* linea_instruccion,
                                                     bool* pc_modificado,
                                                     t_log* logger);

t_core_resultado_instruccion core_ejecutar_instruccion_mmu(t_contexto_ejecucion* contexto,
                                                         const char* linea_instruccion,
                                                         bool* pc_modificado,
                                                         int socket_placa,
                                                         uint32_t tam_pagina,
                                                         uint32_t* pagina_fallida_out,
                                                         t_log* logger);

// --- Interrupciones ---
void core_set_interrupcion_pendiente(bool pendiente);
void core_drenar_interrupciones_pendientes(int socket_planificador, t_log* logger);
bool core_hay_interrupcion(int socket_planificador, t_log* logger);
bool core_hay_interrupcion_para_job(int socket_planificador, uint32_t jid_actual, t_log* logger);

// --- Ciclo de Instrucción Completo ---
t_motivo_desalojo core_ejecutar_ciclo_instruccion(t_contexto_ejecucion* contexto,
                                                int socket_planificador,
                                                int socket_placa,
                                                t_log* logger);

#endif
