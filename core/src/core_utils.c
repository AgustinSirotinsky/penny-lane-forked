#include "core_utils.h"

// --- Configuración MMU y Estado Global ---
static uint32_t core_tam_pagina_global = 64;
static uint32_t core_ultima_pagina_fallida_global = 0;
static int core_socket_planificador_global = -1;

void core_set_tam_pagina(uint32_t tam) {
    core_tam_pagina_global = (tam > 0) ? tam : 64;
}

uint32_t core_get_tam_pagina(void) {
    return core_tam_pagina_global;
}

void core_set_ultima_pagina_fallida(uint32_t pag) {
    core_ultima_pagina_fallida_global = pag;
}

uint32_t core_get_ultima_pagina_fallida(void) {
    return core_ultima_pagina_fallida_global;
}

void core_set_socket_planificador(int socket) {
    core_socket_planificador_global = socket;
}

static bool core_enviar_syscall_no_bloqueante(t_contexto_ejecucion* contexto,
                                               t_syscall_tipo tipo,
                                               uint32_t valor,
                                               const char* path_script,
                                               uint32_t* resultado,
                                               t_log* logger) {
    if (core_socket_planificador_global < 0 ||
        (tipo == SYSCALL_TIPO_INIT_JOB && (path_script == NULL || path_script[0] == '\0'))) {
        log_error(logger, "Parámetros inválidos para syscall no bloqueante");
        return false;
    }

    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_uint32(&buffer, (uint32_t)tipo);
    buffer_empaquetar_uint32(&buffer, contexto->jid);
    buffer_empaquetar_uint32(&buffer, valor);
    buffer_empaquetar_string(&buffer, path_script != NULL ? path_script : "");
    t_paquete paquete = {
        .codigo_operacion = SYSCALL_NO_BLOQUEANTE,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, core_socket_planificador_global);
    free(buffer.stream);

    int cod_op = 0;
    if (recv(core_socket_planificador_global, &cod_op, sizeof(cod_op), MSG_WAITALL) !=
            (ssize_t)sizeof(cod_op) ||
        cod_op != SYSCALL_RESPUESTA) {
        log_error(logger, "No se recibió una respuesta válida del Planificador para la syscall");
        return false;
    }

    t_buffer* respuesta = recibir_buffer(core_socket_planificador_global);
    int32_t status = OPERACION_ERROR;
    uint32_t valor_respuesta = 0;
    uint32_t offset = 0;
    bool respuesta_ok = respuesta != NULL &&
        buffer_desempaquetar_int32(respuesta->stream, (uint32_t)respuesta->size, &offset, &status) &&
        buffer_desempaquetar_uint32(respuesta->stream, (uint32_t)respuesta->size, &offset,
                                    &valor_respuesta) &&
        offset == (uint32_t)respuesta->size;
    eliminar_buffer(respuesta);
    if (!respuesta_ok || status != OPERACION_OK) {
        log_error(logger, "El Planificador no pudo completar la syscall (tipo %u)", (uint32_t)tipo);
        return false;
    }
    if (resultado != NULL) *resultado = valor_respuesta;
    return true;
}

static bool core_enviar_syscall_bloqueante(t_contexto_ejecucion* contexto,
                                           t_syscall_tipo tipo,
                                           const char* nombre,
                                           uint32_t dir_logica,
                                           uint32_t tamanio,
                                           int socket_placa,
                                           uint32_t tam_pagina,
                                           uint32_t* pagina_fallida_out,
                                           t_log* logger) {
    if (pagina_fallida_out != NULL) *pagina_fallida_out = UINT32_MAX;
    bool requiere_nombre = (tipo == SYSCALL_TIPO_LOAD_BATCH ||
                            tipo == SYSCALL_TIPO_SAVE_CHECKPOINT ||
                            tipo == SYSCALL_TIPO_LOAD_CHECKPOINT ||
                            tipo == SYSCALL_TIPO_DELETE_CHECKPOINT);
    bool opera_memoria = (tipo != SYSCALL_TIPO_DELETE_CHECKPOINT);

    if (core_socket_planificador_global < 0 ||
        (requiere_nombre && (nombre == NULL || nombre[0] == '\0')) ||
        (opera_memoria && (tam_pagina == 0 || socket_placa < 0))) {
        log_error(logger, "Parámetros inválidos para syscall bloqueante");
        return false;
    }

    uint32_t cant_rangos = 0;
    t_rango_direccion_fisica* rangos = NULL;

    if (opera_memoria) {
        uint64_t fin_rango = (uint64_t)dir_logica + tamanio;
        uint64_t paginas = tamanio == 0
            ? 0
            : ((uint64_t)(dir_logica % tam_pagina) + tamanio + tam_pagina - 1) / tam_pagina;
        if (fin_rango > UINT32_MAX || paginas > UINT32_MAX) {
            log_error(logger, "Rango inválido para syscall bloqueante (tipo %u)", (uint32_t)tipo);
            return false;
        }

        cant_rangos = (uint32_t)paginas;
        rangos = cant_rangos > 0
            ? calloc(cant_rangos, sizeof(t_rango_direccion_fisica))
            : NULL;
        if (cant_rangos > 0 && rangos == NULL) {
            log_error(logger, "No hay memoria para traducir el rango de syscall bloqueante");
            return false;
        }

        uint32_t procesados = 0;
        for (uint32_t i = 0; i < cant_rangos; i++) {
            uint32_t dl = dir_logica + procesados;
            uint32_t offset = dl % tam_pagina;
            uint32_t tramo = tamanio - procesados;
            uint32_t disponible = tam_pagina - offset;
            if (tramo > disponible) tramo = disponible;

            t_mmu_traduccion traduccion;
            uint32_t pagina_fallida = 0;
            if (!mmu_traducir_direccion(contexto->jid, dl, socket_placa, tam_pagina,
                                        &traduccion, &pagina_fallida, logger)) {
                if (pagina_fallida_out != NULL) *pagina_fallida_out = pagina_fallida;
                free(rangos);
                mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                return false;
            }

            rangos[i].direccion_fisica = traduccion.dir_fisica;
            rangos[i].tamanio = tramo;
            procesados += tramo;
        }
    }

    // La syscall fue ejecutada en CPU: se incrementa el PC para que al desbloquearse continúe en la siguiente instrucción
    contexto->registros.pc++;

    enviar_syscall_bloqueante(core_socket_planificador_global,
                              tipo,
                              contexto,
                              nombre != NULL ? nombre : "",
                              opera_memoria ? tamanio : 0,
                              rangos,
                              cant_rangos);
    free(rangos);

    if (pagina_fallida_out != NULL) *pagina_fallida_out = 0;
    return true;
}

// --- Validación y Logger ---

bool es_numero_valido(const char* str) {
    if (str == NULL || *str == '\0') {
        return false;
    }
    for (int i = 0; str[i] != '\0'; i++) {
        if (!isdigit((unsigned char)str[i])) {
            return false;
        }
    }
    return true;
}

t_log* iniciar_core_logger(char* id_core, char* log_level) {
    char nombre_archivo[64];
    snprintf(nombre_archivo, sizeof(nombre_archivo), "core_%s.log", id_core);

    char nombre_proceso[64];
    snprintf(nombre_proceso, sizeof(nombre_proceso), "core_%s", id_core);

    t_log* logger = log_create(nombre_archivo, nombre_proceso, 1, log_level_from_string(log_level));
    if (logger == NULL) {
        fprintf(stderr, "Error al crear el archivo de log %s\n", nombre_archivo);
        exit(EXIT_FAILURE);
    }
    return logger;
}

// --- Conexiones de Red ---

int conectar_a_planificador(t_config* config, t_log* logger) {
    char* ip = config_get_string_value(config, "IP_PLANIFICADOR");
    char* puerto = config_get_string_value(config, "PUERTO_PLANIFICADOR");

    int socket_planificador = crear_conexion(ip, puerto, logger);
    if (socket_planificador == -1) {
        log_error(logger, "No se pudo establecer conexión con el Planificador en %s:%s", ip, puerto);
        return -1;
    }

    enviar_handshake(socket_planificador, CORE);
    log_info(logger, "## Conectado a Planificador exitosamente");
    return socket_planificador;
}

int conectar_a_placa(t_config* config, t_log* logger) {
    char* ip = config_get_string_value(config, "IP_PLACA");
    char* puerto = config_get_string_value(config, "PUERTO_PLACA");

    int socket_placa = crear_conexion(ip, puerto, logger);
    if (socket_placa == -1) {
        log_warning(logger, "No se pudo conectar a la Placa en %s:%s (módulo no disponible actualmente).", ip, puerto);
        return -1;
    }

    enviar_handshake(socket_placa, CORE);
    log_info(logger, "## Conectado a Placa exitosamente");
    return socket_placa;
}

bool core_solicitar_tam_pagina_placa(int socket_placa, t_log* logger) {
    if (socket_placa < 0) {
        return false;
    }

    enviar_placa_obtener_tam_pagina(socket_placa);

    int cod_op = 0;
    if (recv(socket_placa, &cod_op, sizeof(int), MSG_WAITALL) != (ssize_t)sizeof(int) ||
        cod_op != PLACA_RESPUESTA_TAM_PAGINA) {
        log_warning(logger, "No se recibió respuesta válida de Placa al consultar TAM_PAGINA (op: %d)", cod_op);
        return false;
    }

    t_buffer* buffer = recibir_buffer(socket_placa);
    if (buffer == NULL) {
        log_warning(logger, "Buffer nulo recibido de Placa al consultar TAM_PAGINA");
        return false;
    }

    uint32_t tam_pagina = 0;
    bool ok = deserializar_placa_respuesta_tam_pagina(buffer->stream, (uint32_t)buffer->size, &tam_pagina);
    eliminar_buffer(buffer);

    if (!ok || tam_pagina == 0) {
        log_warning(logger, "Tamaño de página inválido recibido desde Placa (%u)", tam_pagina);
        return false;
    }

    core_set_tam_pagina(tam_pagina);
    log_info(logger, "## Tamaño de página recibido desde Placa: %u", tam_pagina);
    return true;
}

void enviar_paquete_prueba(int socket_destino, char* id_core, char* nombre_destino, t_log* logger) {
    char mensaje[128];
    snprintf(mensaje, sizeof(mensaje), "hola desde Core ID %s", id_core);

    enviar_mensaje(mensaje, socket_destino);
    log_debug(logger, "Paquete de prueba enviado a %s: '%s'", nombre_destino, mensaje);
}

// --- Registros y Operandos ---

bool core_leer_registro(const t_registros_core* regs, const char* nombre_reg, uint32_t* valor_out) {
    if (regs == NULL || nombre_reg == NULL || valor_out == NULL) return false;
    if (strcasecmp(nombre_reg, "PC") == 0) { *valor_out = regs->pc; return true; }
    if (strcasecmp(nombre_reg, "P0") == 0) { *valor_out = regs->p0; return true; }
    if (strcasecmp(nombre_reg, "P1") == 0) { *valor_out = regs->p1; return true; }
    if (strcasecmp(nombre_reg, "P2") == 0) { *valor_out = regs->p2; return true; }
    if (strcasecmp(nombre_reg, "P3") == 0) { *valor_out = regs->p3; return true; }
    if (strcasecmp(nombre_reg, "P4") == 0) { *valor_out = regs->p4; return true; }
    if (strcasecmp(nombre_reg, "P5") == 0) { *valor_out = regs->p5; return true; }
    if (strcasecmp(nombre_reg, "AX") == 0) { *valor_out = regs->ax; return true; }
    if (strcasecmp(nombre_reg, "BX") == 0) { *valor_out = regs->bx; return true; }
    if (strcasecmp(nombre_reg, "CX") == 0) { *valor_out = regs->cx; return true; }
    if (strcasecmp(nombre_reg, "DX") == 0) { *valor_out = regs->dx; return true; }
    if (strcasecmp(nombre_reg, "E1") == 0) { *valor_out = regs->e1; return true; }
    if (strcasecmp(nombre_reg, "E2") == 0) { *valor_out = regs->e2; return true; }
    if (strcasecmp(nombre_reg, "E3") == 0) { *valor_out = regs->e3; return true; }
    return false;
}

bool core_escribir_registro(t_registros_core* regs, const char* nombre_reg, uint32_t valor) {
    if (regs == NULL || nombre_reg == NULL) return false;
    if (strcasecmp(nombre_reg, "PC") == 0) { regs->pc = valor; return true; }
    if (strcasecmp(nombre_reg, "P0") == 0) { regs->p0 = valor; return true; }
    if (strcasecmp(nombre_reg, "P1") == 0) { regs->p1 = valor; return true; }
    if (strcasecmp(nombre_reg, "P2") == 0) { regs->p2 = valor; return true; }
    if (strcasecmp(nombre_reg, "P3") == 0) { regs->p3 = valor; return true; }
    if (strcasecmp(nombre_reg, "P4") == 0) { regs->p4 = valor; return true; }
    if (strcasecmp(nombre_reg, "P5") == 0) { regs->p5 = valor; return true; }
    if (strcasecmp(nombre_reg, "AX") == 0) { regs->ax = valor; return true; }
    if (strcasecmp(nombre_reg, "BX") == 0) { regs->bx = valor; return true; }
    if (strcasecmp(nombre_reg, "CX") == 0) { regs->cx = valor; return true; }
    if (strcasecmp(nombre_reg, "DX") == 0) { regs->dx = valor; return true; }
    if (strcasecmp(nombre_reg, "E1") == 0) { regs->e1 = valor; return true; }
    if (strcasecmp(nombre_reg, "E2") == 0) { regs->e2 = valor; return true; }
    if (strcasecmp(nombre_reg, "E3") == 0) { regs->e3 = valor; return true; }
    return false;
}

bool core_obtener_valor_operando(const t_registros_core* regs, const char* operando, uint32_t* valor_out) {
    if (regs == NULL || operando == NULL || valor_out == NULL) return false;

    if (core_leer_registro(regs, operando, valor_out)) {
        return true;
    }

    char* endptr = NULL;
    errno = 0;
    unsigned long val = strtoul(operando, &endptr, 10);
    if (endptr != operando && *endptr == '\0' && errno == 0) {
        *valor_out = (uint32_t)val;
        return true;
    }

    return false;
}

static int parsear_tokens_linea(const char* str, char tokens[][64], int max_tokens) {
    int count = 0;
    const char* p = str;
    while (*p != '\0' && count < max_tokens) {
        while (*p != '\0' && isspace((unsigned char)*p)) p++;
        if (*p == '\0') break;
        const char* start = p;
        while (*p != '\0' && !isspace((unsigned char)*p)) p++;
        int len = p - start;
        if (len >= 64) len = 63;
        strncpy(tokens[count], start, len);
        tokens[count][len] = '\0';
        count++;
    }
    return count;
}

t_core_resultado_instruccion core_ejecutar_instruccion_mmu(t_contexto_ejecucion* contexto,
                                                         const char* linea_instruccion,
                                                         bool* pc_modificado,
                                                         int socket_placa,
                                                         uint32_t tam_pagina,
                                                         uint32_t* pagina_fallida_out,
                                                         t_log* logger) {
    if (pc_modificado != NULL) {
        *pc_modificado = false;
    }

    if (contexto == NULL || linea_instruccion == NULL) {
        return CORE_RESULT_ERROR;
    }

    char tokens[8][64];
    int cant_tokens = parsear_tokens_linea(linea_instruccion, tokens, 8);
    if (cant_tokens == 0) {
        return CORE_RESULT_CONTINUAR;
    }

    const char* instruccion = tokens[0];

    // Construir string de parámetros para el log obligatorio
    char parametros_str[192] = "";
    for (int i = 1; i < cant_tokens; i++) {
        if (i > 1) {
            strncat(parametros_str, " ", sizeof(parametros_str) - strlen(parametros_str) - 1);
        }
        strncat(parametros_str, tokens[i], sizeof(parametros_str) - strlen(parametros_str) - 1);
    }

    // Log obligatorio de ejecución
    log_info(logger, "## JID: %u - Ejecutando: %s - %s", contexto->jid, instruccion, parametros_str);

    // --- 1. Instrucciones Básicas ---

    if (strcasecmp(instruccion, "NOOP") == 0) {
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "SET") == 0) {
        if (cant_tokens >= 3) {
            uint32_t val = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[2], &val)) {
                if (!core_escribir_registro(&contexto->registros, tokens[1], val)) {
                    log_warning(logger, "Error en SET: registro destino inválido '%s'", tokens[1]);
                }
            } else {
                log_warning(logger, "Error en SET: operando inválido '%s'", tokens[2]);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "SUM") == 0) {
        if (cant_tokens >= 3) {
            uint32_t val_dest = 0, val_op = 0;
            if (core_leer_registro(&contexto->registros, tokens[1], &val_dest) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &val_op)) {
                core_escribir_registro(&contexto->registros, tokens[1], val_dest + val_op);
            } else {
                log_warning(logger, "Error en SUM: parámetros inválidos '%s' '%s'", tokens[1], tokens[2]);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "SUB") == 0) {
        if (cant_tokens >= 3) {
            uint32_t val_dest = 0, val_op = 0;
            if (core_leer_registro(&contexto->registros, tokens[1], &val_dest) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &val_op)) {
                core_escribir_registro(&contexto->registros, tokens[1], val_dest - val_op);
            } else {
                log_warning(logger, "Error en SUB: parámetros inválidos '%s' '%s'", tokens[1], tokens[2]);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "JNZ") == 0) {
        if (cant_tokens >= 3) {
            uint32_t cond = 0;
            uint32_t target_pc = 0;
            bool ok_cond = core_obtener_valor_operando(&contexto->registros, tokens[1], &cond);
            bool ok_target = core_obtener_valor_operando(&contexto->registros, tokens[2], &target_pc);
            if (ok_cond && ok_target && cond != 0) {
                contexto->registros.pc = target_pc;
                if (pc_modificado != NULL) {
                    *pc_modificado = true;
                }
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "EXIT") == 0) {
        return CORE_RESULT_EXIT;
    }

    if (strcasecmp(instruccion, "INIT_JOB") == 0) {
        if (cant_tokens < 2 ||
            !core_enviar_syscall_no_bloqueante(contexto, SYSCALL_TIPO_INIT_JOB, 0,
                                                cant_tokens >= 2 ? tokens[1] : NULL,
                                                NULL, logger)) {
            log_error(logger, "No se pudo completar INIT_JOB");
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "DELETE_CHECKPOINT") == 0) {
        if (cant_tokens < 2) {
            log_error(logger, "Parámetros insuficientes para DELETE_CHECKPOINT");
            return CORE_RESULT_CONTINUAR;
        }
        uint32_t pagina_fallida = UINT32_MAX;
        if (core_enviar_syscall_bloqueante(contexto, SYSCALL_TIPO_DELETE_CHECKPOINT, tokens[1],
                                           0, 0, socket_placa, tam_pagina, &pagina_fallida, logger)) {
            if (pc_modificado != NULL) *pc_modificado = true;
            return CORE_RESULT_SYSCALL_BLOCKED;
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "LOAD_BATCH") == 0 ||
        strcasecmp(instruccion, "LABEL") == 0 ||
        strcasecmp(instruccion, "REPORT") == 0 ||
        strcasecmp(instruccion, "SAVE_CHECKPOINT") == 0 ||
        strcasecmp(instruccion, "LOAD_CHECKPOINT") == 0) {
        bool tiene_nombre = (strcasecmp(instruccion, "LOAD_BATCH") == 0 ||
                             strcasecmp(instruccion, "SAVE_CHECKPOINT") == 0 ||
                             strcasecmp(instruccion, "LOAD_CHECKPOINT") == 0);
        if ((tiene_nombre && cant_tokens < 4) || (!tiene_nombre && cant_tokens < 3)) {
            log_error(logger, "Parámetros insuficientes para %s", instruccion);
            return CORE_RESULT_CONTINUAR;
        }

        uint32_t dir_logica = 0;
        uint32_t tamanio = 0;
        const char* nombre = tiene_nombre ? tokens[1] : "";
        const char* token_dir = tiene_nombre ? tokens[2] : tokens[1];
        const char* token_tam = tiene_nombre ? tokens[3] : tokens[2];
        if (!core_obtener_valor_operando(&contexto->registros, token_dir, &dir_logica) ||
            !core_obtener_valor_operando(&contexto->registros, token_tam, &tamanio)) {
            log_error(logger, "Parámetros inválidos para %s", instruccion);
            return CORE_RESULT_CONTINUAR;
        }

        t_syscall_tipo tipo = SYSCALL_TIPO_REPORT;
        if (strcasecmp(instruccion, "LOAD_BATCH") == 0) {
            tipo = SYSCALL_TIPO_LOAD_BATCH;
        } else if (strcasecmp(instruccion, "LABEL") == 0) {
            tipo = SYSCALL_TIPO_LABEL;
        } else if (strcasecmp(instruccion, "SAVE_CHECKPOINT") == 0) {
            tipo = SYSCALL_TIPO_SAVE_CHECKPOINT;
        } else if (strcasecmp(instruccion, "LOAD_CHECKPOINT") == 0) {
            tipo = SYSCALL_TIPO_LOAD_CHECKPOINT;
        }

        uint32_t pagina_fallida = UINT32_MAX;
        if (core_enviar_syscall_bloqueante(contexto, tipo, nombre, dir_logica, tamanio,
                                           socket_placa, tam_pagina, &pagina_fallida, logger)) {
            if (pc_modificado != NULL) *pc_modificado = true;
            return CORE_RESULT_SYSCALL_BLOCKED;
        }
        if (pagina_fallida != UINT32_MAX) {
            if (pagina_fallida_out != NULL) *pagina_fallida_out = pagina_fallida;
            core_set_ultima_pagina_fallida(pagina_fallida);
            return CORE_RESULT_PAGE_FAULT;
        }
        return CORE_RESULT_CONTINUAR;
    }

    // --- 2. Instrucciones de Memoria Básica (READ / WRITE / MOV_IN / MOV_OUT / COPY) ---

    if (strcasecmp(instruccion, "READ") == 0 || strcasecmp(instruccion, "MOV_IN") == 0) {
        if (cant_tokens >= 3) {
            uint32_t dir_logica = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[2], &dir_logica)) {
                uint32_t pf = 0;
                if (!mmu_verificar_rango(contexto->jid, dir_logica, sizeof(uint32_t),
                                         socket_placa, tam_pagina, &pf, logger)) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }

                uint32_t valor_leido = 0;
                t_mmu_resultado res = mmu_leer_memoria(contexto->jid, dir_logica, sizeof(uint32_t),
                                                       &valor_leido, socket_placa, tam_pagina, &pf, logger);
                if (res == MMU_RESULT_PAGE_FAULT) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }
                if (res == MMU_RESULT_OK) {
                    core_escribir_registro(&contexto->registros, tokens[1], valor_leido);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                }
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "WRITE") == 0 || strcasecmp(instruccion, "MOV_OUT") == 0) {
        if (cant_tokens >= 3) {
            uint32_t dir_logica = 0, valor_a_escribir = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_logica) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &valor_a_escribir)) {
                uint32_t pf = 0;
                if (!mmu_verificar_rango(contexto->jid, dir_logica, sizeof(uint32_t),
                                         socket_placa, tam_pagina, &pf, logger)) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }

                t_mmu_resultado res = mmu_escribir_memoria(contexto->jid, dir_logica, sizeof(uint32_t),
                                                           &valor_a_escribir, socket_placa, tam_pagina, &pf, logger);
                if (res == MMU_RESULT_PAGE_FAULT) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }
                if (res == MMU_RESULT_OK) {
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                }
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "COPY") == 0) {
        if (cant_tokens >= 4) {
            uint32_t dir_dest = 0, dir_orig = 0, tam = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_dest) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &dir_orig) &&
                core_obtener_valor_operando(&contexto->registros, tokens[3], &tam)) {
                if (tam > 0) {
                    uint32_t pf = 0;
                    if (!mmu_verificar_rango(contexto->jid, dir_orig, tam, socket_placa, tam_pagina, &pf, logger) ||
                        !mmu_verificar_rango(contexto->jid, dir_dest, tam, socket_placa, tam_pagina, &pf, logger)) {
                        if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                        core_set_ultima_pagina_fallida(pf);
                        mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                        return CORE_RESULT_PAGE_FAULT;
                    }

                    void* tmp_buf = malloc(tam);
                    if (tmp_buf != NULL) {
                        mmu_leer_memoria(contexto->jid, dir_orig, tam, tmp_buf, socket_placa, tam_pagina, &pf, logger);
                        mmu_escribir_memoria(contexto->jid, dir_dest, tam, tmp_buf, socket_placa, tam_pagina, &pf, logger);
                        free(tmp_buf);
                    }
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                }
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    // --- 3. Instrucciones de Entrenamiento (FORWARD / BACKWARD / UPDATE) ---

    if (strcasecmp(instruccion, "FORWARD") == 0) {
        if (cant_tokens >= 5) {
            uint32_t dir_pesos = 0, dir_entrada = 0, dir_salida = 0, acumulador = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_pesos) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &dir_entrada) &&
                core_obtener_valor_operando(&contexto->registros, tokens[3], &dir_salida) &&
                core_obtener_valor_operando(&contexto->registros, tokens[4], &acumulador)) {
                uint32_t pf = 0;
                if (!mmu_verificar_rango(contexto->jid, dir_pesos, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_entrada, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_salida, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger)) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }

                uint32_t e1 = 0, e2 = 0;
                mmu_leer_memoria(contexto->jid, dir_pesos, sizeof(uint32_t), &e1, socket_placa, tam_pagina, &pf, logger);
                mmu_leer_memoria(contexto->jid, dir_entrada, sizeof(uint32_t), &e2, socket_placa, tam_pagina, &pf, logger);
                contexto->registros.e1 = e1;
                contexto->registros.e2 = e2;

                uint32_t nuevo_acum = acumulador + (e1 * e2);
                core_escribir_registro(&contexto->registros, tokens[4], nuevo_acum);
                contexto->registros.e3 = nuevo_acum;

                mmu_escribir_memoria(contexto->jid, dir_salida, sizeof(uint32_t),
                                     &contexto->registros.e3, socket_placa, tam_pagina, &pf, logger);
                mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "BACKWARD") == 0) {
        if (cant_tokens >= 5) {
            uint32_t dir_pesos = 0, dir_act = 0, dir_grad = 0, acumulador = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_pesos) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &dir_act) &&
                core_obtener_valor_operando(&contexto->registros, tokens[3], &dir_grad) &&
                core_obtener_valor_operando(&contexto->registros, tokens[4], &acumulador)) {
                uint32_t pf = 0;
                if (!mmu_verificar_rango(contexto->jid, dir_pesos, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_act, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_grad, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger)) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }

                uint32_t e1 = 0, e2 = 0;
                mmu_leer_memoria(contexto->jid, dir_pesos, sizeof(uint32_t), &e1, socket_placa, tam_pagina, &pf, logger);
                mmu_leer_memoria(contexto->jid, dir_act, sizeof(uint32_t), &e2, socket_placa, tam_pagina, &pf, logger);
                contexto->registros.e1 = e1;
                contexto->registros.e2 = e2;

                uint32_t nuevo_acum = acumulador - (e1 * e2);
                core_escribir_registro(&contexto->registros, tokens[4], nuevo_acum);
                contexto->registros.e3 = nuevo_acum;

                mmu_escribir_memoria(contexto->jid, dir_grad, sizeof(uint32_t),
                                     &contexto->registros.e3, socket_placa, tam_pagina, &pf, logger);
                mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "UPDATE") == 0) {
        if (cant_tokens >= 4) {
            uint32_t dir_grad = 0, dir_estado = 0, dir_pesos = 0;
            if (core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_grad) &&
                core_obtener_valor_operando(&contexto->registros, tokens[2], &dir_estado) &&
                core_obtener_valor_operando(&contexto->registros, tokens[3], &dir_pesos)) {
                uint32_t pf = 0;
                if (!mmu_verificar_rango(contexto->jid, dir_grad, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_estado, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger) ||
                    !mmu_verificar_rango(contexto->jid, dir_pesos, sizeof(uint32_t), socket_placa, tam_pagina, &pf, logger)) {
                    if (pagina_fallida_out != NULL) *pagina_fallida_out = pf;
                    core_set_ultima_pagina_fallida(pf);
                    mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
                    return CORE_RESULT_PAGE_FAULT;
                }

                uint32_t e1 = 0, e2 = 0, e3 = 0;
                mmu_leer_memoria(contexto->jid, dir_grad, sizeof(uint32_t), &e1, socket_placa, tam_pagina, &pf, logger);
                mmu_leer_memoria(contexto->jid, dir_estado, sizeof(uint32_t), &e2, socket_placa, tam_pagina, &pf, logger);
                mmu_leer_memoria(contexto->jid, dir_pesos, sizeof(uint32_t), &e3, socket_placa, tam_pagina, &pf, logger);
                contexto->registros.e1 = e1;
                e2 = (e2 + e1) / 2;
                e3 = e3 - e2;
                contexto->registros.e2 = e2;
                contexto->registros.e3 = e3;

                mmu_escribir_memoria(contexto->jid, dir_estado, sizeof(uint32_t),
                                     &contexto->registros.e2, socket_placa, tam_pagina, &pf, logger);
                mmu_escribir_memoria(contexto->jid, dir_pesos, sizeof(uint32_t),
                                     &contexto->registros.e3, socket_placa, tam_pagina, &pf, logger);
                mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            }
        }
        return CORE_RESULT_CONTINUAR;
    }

    // --- 4. Asignación y Liberación Dinámica (ALLOC / FREE) ---

    if (strcasecmp(instruccion, "ALLOC") == 0) {
        uint32_t tamanio = 0;
        uint32_t dir_logica = 0;
        if (cant_tokens < 3 ||
            !core_obtener_valor_operando(&contexto->registros, tokens[2], &tamanio) ||
            !core_enviar_syscall_no_bloqueante(contexto, SYSCALL_TIPO_ALLOC, tamanio, NULL,
                                                &dir_logica, logger) ||
            !core_escribir_registro(&contexto->registros, tokens[1], dir_logica)) {
            log_error(logger, "No se pudo completar ALLOC");
        }
        return CORE_RESULT_CONTINUAR;
    }

    if (strcasecmp(instruccion, "FREE") == 0) {
        uint32_t dir_logica = 0;
        if (cant_tokens < 2 ||
            !core_obtener_valor_operando(&contexto->registros, tokens[1], &dir_logica) ||
            !core_enviar_syscall_no_bloqueante(contexto, SYSCALL_TIPO_FREE, dir_logica, NULL,
                                                NULL, logger)) {
            log_error(logger, "No se pudo completar FREE");
        }
        return CORE_RESULT_CONTINUAR;
    }

    log_warning(logger, "Instrucción no soportada: %s", instruccion);
    return CORE_RESULT_CONTINUAR;
}

t_core_resultado_instruccion core_ejecutar_instruccion(t_contexto_ejecucion* contexto,
                                                     const char* linea_instruccion,
                                                     bool* pc_modificado,
                                                     t_log* logger) {
    uint32_t pag_fault = 0;
    return core_ejecutar_instruccion_mmu(contexto, linea_instruccion, pc_modificado,
                                         -1, core_get_tam_pagina(), &pag_fault, logger);
}

// --- Interrupciones ---

static volatile bool interrupcion_pendiente_flag = false;

void core_set_interrupcion_pendiente(bool pendiente) {
    interrupcion_pendiente_flag = pendiente;
}

void core_drenar_interrupciones_pendientes(int socket_planificador, t_log* logger) {
    if (socket_planificador < 0) {
        return;
    }

    while (1) {
        int cod_op = 0;
        ssize_t bytes = recv(socket_planificador, &cod_op, sizeof(int), MSG_DONTWAIT | MSG_PEEK);
        if (bytes != (ssize_t)sizeof(int) || cod_op != INTERRUPCION) {
            break;
        }

        if (recv(socket_planificador, &cod_op, sizeof(int), MSG_WAITALL) != (ssize_t)sizeof(int)) {
            break;
        }

        t_buffer* buf = recibir_buffer(socket_planificador);
        uint32_t jid_interrumpido = 0;
        bool tiene_jid = false;
        if (buf != NULL) {
            tiene_jid = deserializar_interrupcion(buf->stream, (uint32_t)buf->size, &jid_interrumpido);
            eliminar_buffer(buf);
        }

        if (tiene_jid) {
            log_info(logger, "## Interrupción tardía descartada (JID: %u)", jid_interrumpido);
        } else {
            log_info(logger, "## Interrupción tardía descartada");
        }
    }
}

bool core_hay_interrupcion(int socket_planificador, t_log* logger) {
    if (interrupcion_pendiente_flag) {
        interrupcion_pendiente_flag = false;
        log_info(logger, "## Interrupción recibida");
        return true;
    }

    if (socket_planificador < 0) {
        return false;
    }

    int cod_op = 0;
    ssize_t bytes = recv(socket_planificador, &cod_op, sizeof(int), MSG_DONTWAIT | MSG_PEEK);
    if (bytes == (ssize_t)sizeof(int) && cod_op == INTERRUPCION) {
        if (recv(socket_planificador, &cod_op, sizeof(int), MSG_WAITALL) != (ssize_t)sizeof(int)) {
            return false;
        }
        t_buffer* buf = recibir_buffer(socket_planificador);
        if (buf != NULL) {
            eliminar_buffer(buf);
        }
        log_info(logger, "## Interrupción recibida");
        return true;
    }

    return false;
}

bool core_hay_interrupcion_para_job(int socket_planificador, uint32_t jid_actual, t_log* logger) {
    if (interrupcion_pendiente_flag) {
        interrupcion_pendiente_flag = false;
        log_info(logger, "## Interrupción recibida");
        return true;
    }

    if (socket_planificador < 0) {
        return false;
    }

    while (1) {
        int cod_op = 0;
        ssize_t bytes = recv(socket_planificador, &cod_op, sizeof(int), MSG_DONTWAIT | MSG_PEEK);
        if (bytes != (ssize_t)sizeof(int) || cod_op != INTERRUPCION) {
            return false;
        }

        if (recv(socket_planificador, &cod_op, sizeof(int), MSG_WAITALL) != (ssize_t)sizeof(int)) {
            return false;
        }

        t_buffer* buf = recibir_buffer(socket_planificador);
        uint32_t jid_interrumpido = 0;
        bool tiene_jid = false;
        if (buf != NULL) {
            tiene_jid = deserializar_interrupcion(buf->stream, (uint32_t)buf->size, &jid_interrumpido);
            eliminar_buffer(buf);
        }

        if (tiene_jid && jid_interrumpido != jid_actual) {
            log_info(logger, "## Interrupción tardía descartada (JID recibido: %u, JID actual: %u)",
                     jid_interrumpido, jid_actual);
            continue;
        }

        log_info(logger, "## Interrupción recibida");
        return true;
    }
}

// --- Ciclo de Instrucción Completo ---

t_motivo_desalojo core_ejecutar_ciclo_instruccion(t_contexto_ejecucion* contexto,
                                                int socket_planificador,
                                                int socket_placa,
                                                t_log* logger) {
    t_motivo_desalojo motivo = MOTIVO_EXIT;

    if (socket_planificador >= 0) {
        core_set_socket_planificador(socket_planificador);
    }

    while (1) {
        // a. FETCH
        log_info(logger, "## JID: %u - FETCH - Program Counter: %u", contexto->jid, contexto->registros.pc);

        char* linea = NULL;
        if (socket_placa != -1) {
            enviar_fetch_instruccion(socket_placa, contexto->jid, contexto->registros.pc);
            linea = recibir_respuesta_instruccion(socket_placa);
            if (linea == NULL) {
                log_error(logger, "Error al recibir instrucción de Placa para JID %u, PC %u",
                          contexto->jid, contexto->registros.pc);
                motivo = MOTIVO_EXIT;
                break;
            }
        } else {
            linea = strdup("EXIT");
        }

        // b & c. DECODE y EXECUTE
        bool pc_modificado = false;
        uint32_t pag_fault = 0;
        t_core_resultado_instruccion resultado = core_ejecutar_instruccion_mmu(contexto,
                                                                             linea,
                                                                             &pc_modificado,
                                                                             socket_placa,
                                                                             core_get_tam_pagina(),
                                                                             &pag_fault,
                                                                             logger);
        free(linea);

        if (resultado == CORE_RESULT_EXIT) {
            motivo = MOTIVO_EXIT;
            mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            break;
        }

        if (resultado == CORE_RESULT_PAGE_FAULT) {
            core_set_ultima_pagina_fallida(pag_fault);
            motivo = MOTIVO_PAGE_FAULT;
            mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            // IMPORTANTE: Se interrumpe el ciclo SIN incrementar PC
            break;
        }

        if (resultado == CORE_RESULT_SYSCALL_BLOCKED) {
            motivo = MOTIVO_SYSCALL;
            break;
        }

        // d. ACTUALIZAR PC
        if (!pc_modificado) {
            contexto->registros.pc++;
        }

        // e. CHECK INTERRUPT
        if (core_hay_interrupcion_para_job(socket_planificador, contexto->jid, logger)) {
            motivo = MOTIVO_QUANTUM;
            mmu_deslockear_paginas(contexto->jid, socket_placa, logger);
            break;
        }
    }

    return motivo;
}
