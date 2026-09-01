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

typedef struct {
    char* log_level;
    char* ip_planificador;
    char* puerto_planificador;
    char* ip_placa;
    char* puerto_placa;
    t_config* config_raw;
    t_log* logger;
} t_core_config;

// --- Configuración y Validación ---
bool es_numero_valido(const char* str);
t_core_config* cargar_core_config(char* path);
void destruir_core_config(t_core_config* config);
t_log* iniciar_core_logger(char* id_core, char* log_level);

// --- Conexiones de Red ---
int conectar_a_planificador(t_core_config* config, t_log* logger);
int conectar_a_placa(t_core_config* config, t_log* logger);
void enviar_paquete_prueba(int socket_planificador, char* id_core, t_log* logger);

#endif
