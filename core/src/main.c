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

    log_debug(logger, "Iniciando Core ID %s con archivo de configuración %s...", id_core, path_config);

    int socket_planificador = conectar_a_planificador(config, logger);
    if (socket_planificador == -1) {
        log_error(logger, "No se pudo conectar al Planificador. Abortando...");
        config_destroy(config);
        log_destroy(logger);
        return EXIT_FAILURE;
    }

    int socket_placa = conectar_a_placa(config, logger);

    while (1) {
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

                log_debug(logger, "Job %u despachado a Core ID %s (PC inicial: %u)",
                          contexto->jid, id_core, contexto->registros.pc);

                t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(contexto,
                                                                          socket_planificador,
                                                                          socket_placa,
                                                                          logger);

                enviar_desalojo_job(socket_planificador, contexto, motivo);
                contexto_destroy(contexto);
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
