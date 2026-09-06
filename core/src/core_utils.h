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

// --- Validación y Logger ---
bool es_numero_valido(const char* str);
t_log* iniciar_core_logger(char* id_core, char* log_level);

// --- Conexiones de Red ---
int conectar_a_planificador(t_config* config, t_log* logger);
int conectar_a_placa(t_config* config, t_log* logger);
void enviar_paquete_prueba(int socket_destino, char* id_core, char* nombre_destino, t_log* logger);

#endif
