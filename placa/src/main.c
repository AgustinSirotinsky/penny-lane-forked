#include "main.h"

t_config* placa_config = NULL;
t_log*    placa_logger = NULL;

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [Path Config]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];

    placa_config = iniciar_config(path_config);

    char* log_level = config_get_string_value(placa_config, "LOG_LEVEL");
    placa_logger = iniciar_placa_logger(log_level);

    log_debug(placa_logger, "Iniciando módulo Placa con archivo de configuración %s...", path_config);

    placa_inicializar_estructuras();

    int socket_servidor = iniciar_servidor_placa(placa_config, placa_logger);
    if (socket_servidor <= 0) {
        log_error(placa_logger, "No se pudo levantar el servidor de Placa");
        placa_destruir_estructuras();
        config_destroy(placa_config);
        log_destroy(placa_logger);
        return EXIT_FAILURE;
    }

    int* p_socket = malloc(sizeof(int));
    *p_socket = socket_servidor;

    pthread_t hilo_conexiones;
    if (pthread_create(&hilo_conexiones, NULL, escuchar_conexiones, p_socket) != 0) {
        log_error(placa_logger, "Error al crear hilo de escucha de conexiones");
        free(p_socket);
        close(socket_servidor);
        placa_destruir_estructuras();
        config_destroy(placa_config);
        log_destroy(placa_logger);
        return EXIT_FAILURE;
    }

    pthread_join(hilo_conexiones, NULL);

    log_debug(placa_logger, "Finalizando módulo Placa...");
    close(socket_servidor);
    placa_destruir_estructuras();
    config_destroy(placa_config);
    log_destroy(placa_logger);

    return 0;
}
