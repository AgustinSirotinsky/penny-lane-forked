#ifndef STORAGE_UTILS_H_
#define STORAGE_UTILS_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/config.h>
#include <commons/log.h>
#include <commons/string.h>
#include <utils/utils.h>

typedef struct {
    int      socket;
    t_modulo modulo;
    char     nombre[32];
} t_cliente_storage;

t_log* iniciar_storage_logger(char* log_level);

int   iniciar_servidor_storage(t_config* config, t_log* logger);
void* escuchar_conexiones(void* arg);
void* atender_cliente(void* arg);

#endif
