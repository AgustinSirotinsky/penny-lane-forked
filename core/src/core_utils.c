#include "core_utils.h"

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

t_core_resultado_instruccion core_ejecutar_instruccion(t_contexto_ejecucion* contexto,
                                                     const char* linea_instruccion,
                                                     bool* pc_modificado,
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

    // Construir string de parámetros
    char parametros_str[192] = "";
    for (int i = 1; i < cant_tokens; i++) {
        if (i > 1) {
            strncat(parametros_str, " ", sizeof(parametros_str) - strlen(parametros_str) - 1);
        }
        strncat(parametros_str, tokens[i], sizeof(parametros_str) - strlen(parametros_str) - 1);
    }

    // Log obligatorio de ejecución
    log_info(logger, "## JID: %u - Ejecutando: %s - %s", contexto->jid, instruccion, parametros_str);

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

    log_warning(logger, "Instrucción no soportada en Checkpoint 2: %s", instruccion);
    return CORE_RESULT_CONTINUAR;
}

// --- Interrupciones ---

static volatile bool interrupcion_pendiente_flag = false;

void core_set_interrupcion_pendiente(bool pendiente) {
    interrupcion_pendiente_flag = pendiente;
}

bool core_hay_interrupcion(int socket_planificador, t_log* logger) {
    if (interrupcion_pendiente_flag) {
        interrupcion_pendiente_flag = false;
        log_info(logger, "## Interrupción recibida");
        return true;
    }

    if (socket_planificador <= 0) {
        return false;
    }

    int cod_op = 0;
    ssize_t bytes = recv(socket_planificador, &cod_op, sizeof(int), MSG_DONTWAIT | MSG_PEEK);
    if (bytes == (ssize_t)sizeof(int) && cod_op == INTERRUPCION) {
        recv(socket_planificador, &cod_op, sizeof(int), 0);
        t_buffer* buf = recibir_buffer(socket_planificador);
        if (buf != NULL) {
            eliminar_buffer(buf);
        }
        log_info(logger, "## Interrupción recibida");
        return true;
    }

    return false;
}

// --- Ciclo de Instrucción Completo ---

t_motivo_desalojo core_ejecutar_ciclo_instruccion(t_contexto_ejecucion* contexto,
                                                int socket_planificador,
                                                int socket_placa,
                                                t_log* logger) {
    t_motivo_desalojo motivo = MOTIVO_EXIT;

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
        t_core_resultado_instruccion resultado = core_ejecutar_instruccion(contexto, linea, &pc_modificado, logger);
        free(linea);

        if (resultado == CORE_RESULT_EXIT) {
            motivo = MOTIVO_EXIT;
            break;
        }

        // d. ACTUALIZAR PC
        if (!pc_modificado) {
            contexto->registros.pc++;
        }

        // e. CHECK INTERRUPT
        if (core_hay_interrupcion(socket_planificador, logger)) {
            motivo = MOTIVO_QUANTUM;
            break;
        }
    }

    return motivo;
}
