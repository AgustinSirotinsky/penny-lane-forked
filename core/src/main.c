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
    int socket_placa = conectar_a_placa(config, logger);

    enviar_paquete_prueba(socket_planificador, id_core, "Planificador", logger);
    if (socket_placa != -1) {
        enviar_paquete_prueba(socket_placa, id_core, "Placa", logger);
    }
    char* leido = NULL;
    while (1) {
        leido = readline("CORE> ");
        if (!leido) break;

        if (strcmp(leido, "exit") == 0) {
            free(leido);
            break;
        }

        if (strlen(leido) > 0) {
            printf("Comando no reconocido: '%s'. Escriba 'exit' para salir.\n", leido);
        }
        free(leido);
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
