#ifndef PLACA_UTILS_H_
#define PLACA_UTILS_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/config.h>
#include <commons/log.h>
#include <commons/string.h>
#include <commons/collections/dictionary.h>
#include <utils/utils.h>
#include "memoria_usuario.h"
#include "offload.h"

// --- Estructuras para clientes ---
typedef struct {
    int      socket;
    t_modulo modulo;
    char     nombre[32];
} t_cliente_placa;

// --- Logger ---
t_log* iniciar_placa_logger(char* log_level);

// --- Conexiones y Servidor Multihilo ---
int   iniciar_servidor_placa(t_config* config, t_log* logger);
void* escuchar_conexiones(void* arg);
void* atender_cliente(void* arg);

// --- Gestión de Scripts e Instrucciones ---
void   placa_inicializar_estructuras(void);
void   placa_destruir_estructuras(void);
void   placa_registrar_job(uint32_t jid, const char* path_script);
void   placa_desregistrar_job(uint32_t jid);
char*  placa_obtener_instruccion(uint32_t jid, uint32_t pc);

#endif
