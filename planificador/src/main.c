#include "main.h"

t_config* planificador_config = NULL;
t_log*    planificador_logger = NULL;
char* LOG_LEVEL = NULL;
char* ALGORITMO_PLANIFICACION = NULL;
int socket_placa = -1;
int socket_storage = -1;

static int   conectar_a_modulo(char* ip, char* puerto, char* nombre);
static void* escuchar_cores(void* arg);
static void* atender_core(void* arg);

int main(int argc, char* argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Config] [Path Job Inicial]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    char* path_job_inicial = argv[2];

    planificador_config = iniciar_config(path_config);

    LOG_LEVEL = config_get_string_value(planificador_config, "LOG_LEVEL");
    ALGORITMO_PLANIFICACION = config_get_string_value(planificador_config, "ALGORITMO_PLANIFICACION");

    planificador_logger = log_create("planificador.log", "planificador", 1,
                                     log_level_from_string(LOG_LEVEL));
    if (planificador_logger == NULL) {
        fprintf(stderr, "Error: no se pudo crear el logger\n");
        return EXIT_FAILURE;
    }
    log_debug(planificador_logger, "Iniciando planificador... Job inicial: %s", path_job_inicial);

    socket_placa = conectar_a_modulo(config_get_string_value(planificador_config, "IP_PLACA"),
                                     config_get_string_value(planificador_config, "PUERTO_PLACA"),
                                     "PLACA");
    socket_storage = conectar_a_modulo(config_get_string_value(planificador_config, "IP_STORAGE"),
                                       config_get_string_value(planificador_config, "PUERTO_STORAGE"),
                                       "STORAGE");

    char* puerto_escucha = config_get_string_value(planificador_config, "PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto_escucha, planificador_logger,
                                           "Servidor del planificador");
    if (socket_servidor <= 0) {
        log_error(planificador_logger, "No se pudo iniciar el servidor en el puerto %s", puerto_escucha);
        return EXIT_FAILURE;
    }
    log_debug(planificador_logger, "Servidor del planificador iniciado en puerto %s", puerto_escucha);

    int* p_socket = malloc(sizeof(int));
    *p_socket = socket_servidor;

    pthread_t hilo_conexiones;
    if (pthread_create(&hilo_conexiones, NULL, escuchar_cores, p_socket) != 0) {
        perror("error al crear hilo de escucha");
        free(p_socket);
        return EXIT_FAILURE;
    }
    pthread_join(hilo_conexiones, NULL);

    log_destroy(planificador_logger);
    config_destroy(planificador_config);
    return 0;
}

static int conectar_a_modulo(char* ip, char* puerto, char* nombre) {
    int socket = crear_conexion(ip, puerto, planificador_logger);
    if (socket == -1) {
        log_warning(planificador_logger, "No se pudo conectar con %s (%s:%s). Se continúa.",
                    nombre, ip, puerto);
        return -1;
    }
    enviar_handshake(socket, PLANIFICADOR);
    log_info(planificador_logger, "Conectado a %s (%s:%s)", nombre, ip, puerto);
    return socket;
}

static void* escuchar_cores(void* arg) {
    int socket_servidor = *((int*) arg);
    free(arg);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor, planificador_logger, "Nueva conexión");
        if (socket_cliente == -1) continue;

        int32_t id = handshake_servidor_id(socket_cliente, 0);

        char* nombre;
        switch (id) {
            case CORE:    nombre = "CORE";    break;
            case PLACA:   nombre = "PLACA";   break;
            case STORAGE: nombre = "STORAGE"; break;
            case -1:
                log_warning(planificador_logger, "Error en handshake, cerrando socket");
                close(socket_cliente);
                continue;
            default:      nombre = "DESCONOCIDO"; break;
        }
        log_info(planificador_logger, "## Módulo: %s", nombre);

        int* p_cliente = malloc(sizeof(int));
        *p_cliente = socket_cliente;

        pthread_t hilo;
        pthread_create(&hilo, NULL, atender_core, p_cliente);
        pthread_detach(hilo);
    }
    return NULL;
}

static void* atender_core(void* arg) {
    int socket_cliente = *((int*) arg);
    free(arg);

    while (1) {
        int cod_op;
        if (recv(socket_cliente, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(planificador_logger, "Cliente desconectado.");
            close(socket_cliente);
            return NULL;
        }

        switch (cod_op) {
            case MENSAJE: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    log_info(planificador_logger, "Mensaje recibido: %s", (char*) buffer->stream);
                    eliminar_buffer(buffer);
                }
                break;
            }
            default:
                log_warning(planificador_logger, "Operación desconocida: %d", cod_op);
                break;
        }
    }
    return NULL;
}
