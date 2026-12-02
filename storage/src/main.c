#include "main.h"
 
t_config* storage_config = NULL;
t_log*    storage_logger = NULL;
t_filesystem* storage_fs = NULL;
 
int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);
 
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [Path Config]\n", argv[0]);
        return EXIT_FAILURE;
    }
 
    char* path_config = argv[1];
 
    storage_config = iniciar_config(path_config);
 
    char* log_level = config_get_string_value(storage_config, "LOG_LEVEL");
    storage_logger = iniciar_storage_logger(log_level);
 
    log_debug(storage_logger, "Iniciando módulo Storage con archivo de configuración %s...", path_config);
    // Montar el filesystem: si el volumen no existe, se crea y se formatea.
    storage_fs = fs_iniciar(storage_config, storage_logger);
    if (storage_fs == NULL) {
        log_error(storage_logger, "No se pudo inicializar el filesystem de Storage");
        config_destroy(storage_config);
        log_destroy(storage_logger);
        return EXIT_FAILURE;
    }
 
    // Montar el journal: escritura secuencial para Guardar y Eliminar Checkpoint.
    if (!journal_iniciar(storage_fs->tam_bloque, storage_config, storage_logger)) {
        log_error(storage_logger, "No se pudo inicializar el journal de Storage");
        fs_destroy(storage_fs);
        config_destroy(storage_config);
        log_destroy(storage_logger);
        return EXIT_FAILURE;
    }

        // Recuperación ante fallas: re-aplica los asientos con COMMIT sin APPLIED
    if (!fs_recuperar(storage_fs)) {
        log_error(storage_logger, "No se pudo recuperar el filesystem desde el journal");
        journal_destroy();
        fs_destroy(storage_fs);
        config_destroy(storage_config);
        log_destroy(storage_logger);
        return EXIT_FAILURE;
    }
 
    int socket_servidor = iniciar_servidor_storage(storage_config, storage_logger);
    if (socket_servidor <= 0) {
        log_error(storage_logger, "No se pudo levantar el servidor de Storage");
        journal_destroy();
        fs_destroy(storage_fs);
        config_destroy(storage_config);
        log_destroy(storage_logger);
        return EXIT_FAILURE;
    }
 
    int* p_socket = malloc(sizeof(int));
    *p_socket = socket_servidor;
 
    pthread_t hilo_conexiones;
    if (pthread_create(&hilo_conexiones, NULL, escuchar_conexiones, p_socket) != 0) {
        log_error(storage_logger, "Error al crear hilo de escucha de conexiones");
        free(p_socket);
        close(socket_servidor);
        journal_destroy();
        fs_destroy(storage_fs);
        config_destroy(storage_config);
        log_destroy(storage_logger);
        return EXIT_FAILURE;
    }
 
    // Consola por stdin
    pthread_t hilo_consola;
    if (pthread_create(&hilo_consola, NULL, atender_consola, NULL) != 0) {
        log_error(storage_logger, "Error al crear hilo de la consola");
    } else {
        pthread_detach(hilo_consola);
    }
 
    pthread_join(hilo_conexiones, NULL);
 
    log_debug(storage_logger, "Finalizando módulo Storage...");
    close(socket_servidor);
    journal_destroy();
    fs_destroy(storage_fs);
    config_destroy(storage_config);
    log_destroy(storage_logger);
 
    return 0;
}
 
