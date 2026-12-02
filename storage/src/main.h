#ifndef MAIN_H_
#define MAIN_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <string.h>
#include <readline/readline.h>
#include <commons/log.h>
#include <commons/string.h>
#include <commons/config.h>
#include <utils/utils.h>
#include "storage_utils.h"
#include "fs.h"
#include "consola.h"
#include "journal.h"

extern t_config* storage_config;
extern t_log*    storage_logger;
extern t_filesystem* storage_fs;

#endif
