#ifndef MAIN_H_
#define MAIN_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <string.h>
#include <readline/readline.h>
#include <commons/log.h>
#include <commons/string.h>
#include <commons/config.h>
#include <utils/utils.h>
#include "placa_utils.h"

// Config y logger globales
extern t_config* placa_config;
extern t_log*    placa_logger;

#endif
