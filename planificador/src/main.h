#ifndef PLANIFICADOR_H
#define PLANIFICADOR_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <commons/log.h>
#include <commons/string.h>
#include <commons/config.h>
#include <utils/utils.h>

// Config y logger globales
extern t_config* planificador_config;
extern t_log*    planificador_logger;

// Variables de config de uso frecuente
extern char* LOG_LEVEL;
extern char* ALGORITMO_PLANIFICACION;

// Sockets a otros módulos (se usan en checkpoints siguientes)
extern int socket_placa;
extern int socket_storage;

#endif
