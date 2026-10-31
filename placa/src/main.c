#include "main.h"

#include <readline/history.h>

t_config* placa_config = NULL;
t_log*    placa_logger = NULL;

static void mostrar_info(void) {
    t_memoria_usuario* memoria = memoria_usuario_obtener_instancia();
    uint32_t marcos_totales = memoria_marcos_totales();
    uint32_t marcos_ocupados = memoria_marcos_ocupados();
    uint32_t tam_memoria = memoria->tam_memoria;
    uint32_t tam_pagina = memoria->tam_pagina;
    uint32_t slots_totales = offload_slots_totales();
    uint32_t slots_ocupados = offload_slots_ocupados();
    uint32_t tam_offload = offload_tam_total();
    double porcentaje_memoria = marcos_totales > 0
        ? (double)marcos_ocupados * 100.0 / marcos_totales
        : 0.0;
    double porcentaje_offload = slots_totales > 0
        ? (double)slots_ocupados * 100.0 / slots_totales
        : 0.0;
    printf("Memoria: %.2f%% ocupada (%u/%u bytes)\n",
           porcentaje_memoria, marcos_ocupados * tam_pagina, tam_memoria);
    printf("Offload: %.2f%% ocupado (%u/%u bytes; %u/%u slots)\n",
           porcentaje_offload, slots_ocupados * tam_pagina, tam_offload,
           slots_ocupados, slots_totales);
    printf("Frames: %u libres, %u lockeados, %u totales\n",
           memoria_marcos_libres(), memoria_marcos_lockeados(), marcos_totales);
    printf("Jobs actuales: %u\n", memoria_cantidad_jobs());
}

static void mostrar_tls(void) {
    t_list* jids = memoria_listar_jids_activos();
    if (jids == NULL) {
        printf("TLS: no se pudo obtener la lista de Jobs\n");
        return;
    }

    printf("%-8s  %18s  %14s\n", "JID", "PÁGINAS RESIDENTES", "PÁGINAS TOTALES");
    for (int i = 0; i < list_size(jids); i++) {
        uint32_t* jid = list_get(jids, i);
        if (jid != NULL) {
            printf("%-8u  %18u  %14u\n", *jid,
                   memoria_paginas_residentes_job(*jid),
                   memoria_cantidad_paginas_job(*jid));
        }
    }
    list_destroy_and_destroy_elements(jids, free);
}

static void* atender_consola(void* arg) {
    (void)arg;
    char* linea = NULL;
    while ((linea = readline("placa> ")) != NULL) {
        string_trim(&linea);
        if (!string_is_empty(linea)) {
            add_history(linea);
            char** args = string_split(linea, " ");
            if (string_array_size(args) == 1) {
                string_to_upper(args[0]);
                if (strcmp(args[0], "INFO") == 0) {
                    mostrar_info();
                } else if (strcmp(args[0], "TLS") == 0) {
                    mostrar_tls();
                } else {
                    printf("Comandos disponibles: INFO, TLS\n");
                }
            } else {
                printf("Uso: INFO | TLS\n");
            }
            string_array_destroy(args);
        }
        free(linea);
    }
    return NULL;
}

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

    pthread_t hilo_consola;
    if (pthread_create(&hilo_consola, NULL, atender_consola, NULL) != 0) {
        log_error(placa_logger, "Error al iniciar la consola de Placa");
    } else {
        pthread_detach(hilo_consola);
    }

    pthread_join(hilo_conexiones, NULL);

    log_debug(placa_logger, "Finalizando módulo Placa...");
    close(socket_servidor);
    placa_destruir_estructuras();
    config_destroy(placa_config);
    log_destroy(placa_logger);

    return 0;
}
