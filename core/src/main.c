#include "main.h"

int main(int argc, char* argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Error de uso. Forma esperada: %s [Path Config] [ID Core Numérico]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    char* id_core = argv[2];

    if (!es_numero_valido(id_core)) {
        fprintf(stderr, "Error: El ID del Core debe ser un valor numérico (ej. 1, 2, 3). Recibido: '%s'\n", id_core);
        return EXIT_FAILURE;
    }

    t_core_config* config = cargar_core_config(path_config);
    t_log* logger = iniciar_core_logger(id_core, config->log_level);

    log_info(logger, "Iniciando Core ID %s con archivo de configuración %s...", id_core, path_config);

    int socket_planificador = conectar_a_planificador(config, logger);
    if (socket_planificador == -1) {
        log_error(logger, "Falló la conexión con el Planificador. Finalizando Core.");
        destruir_core_config(config);
        log_destroy(logger);
        return EXIT_FAILURE;
    }

    int socket_placa = conectar_a_placa(config, logger);

    enviar_paquete_prueba(socket_planificador, id_core, logger);

    printf("\n=== Core ID %s activo. Escriba 'exit' para cerrar ===\n\n", id_core);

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

    log_info(logger, "Cerrando conexiones y finalizando Core ID %s...", id_core);

    liberar_conexion(socket_planificador);
    if (socket_placa != -1) {
        liberar_conexion(socket_placa);
    }

    destruir_core_config(config);
    log_destroy(logger);

    return 0;
}
