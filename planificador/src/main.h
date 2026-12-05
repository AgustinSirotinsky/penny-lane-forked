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
#include "colas_estados.h"
#include "planificador_largo_plazo.h"
#include "planificador_corto_plazo.h"

// Config y logger globales
extern t_config* planificador_config;
extern t_log*    planificador_logger;

// Variables de config de uso frecuente
extern char* LOG_LEVEL;
extern char* ALGORITMO_PLANIFICACION;
extern int GRADO_MULTIPROGRAMACION;
extern double ESTIMACION_INICIAL;
extern double HRRN_ALFA;

// Sockets a otros módulos (se usan en checkpoints siguientes)
extern int socket_placa;
extern pthread_mutex_t mutex_socket_placa;
extern int socket_storage;
extern pthread_mutex_t mutex_socket_storage;

//Quantum (duh)
extern int RR_QUANTUM;

#endif
