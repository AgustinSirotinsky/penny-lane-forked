#include "main.h"

int main(int argc, char* argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Error de uso. Forma esperada: %s [Path Config] [ID Core]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    char* id_core = argv[2];
    
    if (!es_numero_valido(id_core)) {
        fprintf(stderr, "Error: El ID del Core debe ser un valor numérico. Recibido: '%s'\n", id_core);
        return EXIT_FAILURE;
    }   

    t_config* config = iniciar_config(path_config);
    char* log_level = config_get_string_value(config, "LOG_LEVEL");
    t_log* logger = iniciar_core_logger(id_core, log_level);

    uint32_t tam_pagina = 64;
    if (config_has_property(config, "TAM_PAGINA")) {
        tam_pagina = (uint32_t)config_get_int_value(config, "TAM_PAGINA");
    }
    core_set_tam_pagina(tam_pagina);

    log_debug(logger, "Iniciando Core ID %s (TAM_PAGINA: %u) con config %s...", id_core, tam_pagina, path_config);

    int socket_planificador = conectar_a_planificador(config, logger);
    if (socket_planificador == -1) {
        log_error(logger, "No se pudo conectar al Planificador. Abortando...");
        config_destroy(config);
        log_destroy(logger);
        return EXIT_FAILURE;
    }
    core_set_socket_planificador(socket_planificador);

    int socket_placa = conectar_a_placa(config, logger);
    if (socket_placa != -1) {
        if (!core_solicitar_tam_pagina_placa(socket_placa, logger)) {
            log_warning(logger, "No se pudo obtener TAM_PAGINA desde Placa; usando valor fallback: %u",
                        core_get_tam_pagina());
        }
    }

    while (1) {
        core_drenar_interrupciones_pendientes(socket_planificador, logger);

        int cod_op = 0;
        if (recv(socket_planificador, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(logger, "Planificador desconectado. Finalizando ejecución del Core ID %s...", id_core);
            break;
        }

        switch (cod_op) {
            case DESPACHO_JOB: {
                t_buffer* buffer = recibir_buffer(socket_planificador);
                if (buffer == NULL) {
                    log_error(logger, "Error al recibir buffer de DESPACHO_JOB");
                    break;
                }

                t_contexto_ejecucion* contexto = deserializar_contexto(buffer->stream);
                eliminar_buffer(buffer);

                if (contexto == NULL) {
                    log_error(logger, "Error al deserializar contexto de ejecución");
                    break;
                }

                core_drenar_interrupciones_pendientes(socket_planificador, logger);

                log_debug(logger, "Job %u despachado a Core ID %s (PC inicial: %u)",
                          contexto->jid, id_core, contexto->registros.pc);

                t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(contexto,
                                                                          socket_planificador,
                                                                          socket_placa,
                                                                          logger);

                if (motivo == MOTIVO_PAGE_FAULT) {
                    uint32_t pag_fallida = core_get_ultima_pagina_fallida();
                    enviar_desalojo_job_con_parametro(socket_planificador, contexto, motivo, pag_fallida);
                } else if (motivo != MOTIVO_SYSCALL) {
                    enviar_desalojo_job(socket_planificador, contexto, motivo);
                }
                if (motivo != MOTIVO_QUANTUM) {
                    core_drenar_interrupciones_pendientes(socket_planificador, logger);
                }
                contexto_destroy(contexto);
                break;
            }
            case INTERRUPCION: {
                t_buffer* buffer = recibir_buffer(socket_planificador);
                uint32_t jid_interrumpido = 0;
                bool tiene_jid = false;
                if (buffer != NULL) {
                    tiene_jid = deserializar_interrupcion(buffer->stream, (uint32_t)buffer->size, &jid_interrumpido);
                    eliminar_buffer(buffer);
                }
                if (tiene_jid) {
                    log_info(logger, "## Interrupción tardía descartada fuera de ejecución (JID: %u)", jid_interrumpido);
                } else {
                    log_info(logger, "## Interrupción tardía descartada fuera de ejecución");
                }
                break;
            }
            case MENSAJE: {
                t_buffer* buffer = recibir_buffer(socket_planificador);
                if (buffer != NULL) {
                    eliminar_buffer(buffer);
                }
                break;
            }
            default:
                log_warning(logger, "Operación inesperada desde Planificador: %d", cod_op);
                break;
        }
    }

    log_debug(logger, "Cerrando conexiones y finalizando Core ID %s...", id_core);
    liberar_conexion(socket_planificador);
    if (socket_placa != -1) {
        liberar_conexion(socket_placa);
    }

    config_destroy(config);
    log_destroy(logger);

    return 0;
}
