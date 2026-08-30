#include "planificador.h"

// --- variables globales ---
t_config* planificador_config = NULL;
t_log*    planificador_logger = NULL;
char* LOG_LEVEL = NULL;
char* ALGORITMO_PLANIFICACION = NULL;
int socket_placa = -1;
int socket_storage = -1;

// --- prototipos internos ---
static int   conectar_a_modulo(char* ip, char* puerto, t_id_modulo id_propio, char* nombre);
static void* escuchar_cores(void* arg);
static void* atender_core(void* arg);

int main(int argc, char* argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Config] [Path Job Inicial]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    char* path_job_inicial = argv[2];

    // Config
    planificador_config = iniciar_config(path_config);
    if (planificador_config == NULL) {
        fprintf(stderr, "Error: no se pudo cargar el config %s\n", path_config);
        return EXIT_FAILURE;
    }

    LOG_LEVEL = config_get_string_value(planificador_config, "LOG_LEVEL");
    ALGORITMO_PLANIFICACION = config_get_string_value(planificador_config, "ALGORITMO_PLANIFICACION");

    // Logger
    planificador_logger = log_create("planificador.log", "planificador", 1,
                                     log_level_from_string(LOG_LEVEL));
    if (planificador_logger == NULL) {
        fprintf(stderr, "Error: no se pudo crear el logger\n");
        return EXIT_FAILURE;
    }
    log_debug(planificador_logger, "Iniciando planificador... Job inicial: %s", path_job_inicial);

    // Conexiones salientes (cliente) a Placa y Storage.
    // Para el checkpoint 1 no son fatales: si el módulo aún no está levantado, se loguea y se sigue.
    socket_placa = conectar_a_modulo(config_get_string_value(planificador_config, "IP_PLACA"),
                                     config_get_string_value(planificador_config, "PUERTO_PLACA"),
                                     ID_PLANIFICADOR, "PLACA");
    socket_storage = conectar_a_modulo(config_get_string_value(planificador_config, "IP_STORAGE"),
                                       config_get_string_value(planificador_config, "PUERTO_STORAGE"),
                                       ID_PLANIFICADOR, "STORAGE");

    // Servidor para Cores (siempre escuchando), atendido en un hilo.
    char* puerto_escucha = config_get_string_value(planificador_config, "PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto_escucha, planificador_logger);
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

// Se conecta a un módulo servidor y manda el handshake de identificación.
static int conectar_a_modulo(char* ip, char* puerto, t_id_modulo id_propio, char* nombre) {
    int socket = crear_conexion(ip, puerto);
    if (socket == -1) {
        log_warning(planificador_logger, "No se pudo conectar con %s (%s:%s). Se continúa.",
                    nombre, ip, puerto);
        return -1;
    }
    t_paquete* paquete = crear_paquete(HANDSHAKE);
    agregar_a_paquete(paquete, &id_propio, sizeof(t_id_modulo));
    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);

    log_info(planificador_logger, "Conectado a %s (%s:%s)", nombre, ip, puerto);
    return socket;
}

// Accept-loop permanente: por cada Core que se conecta, un hilo detached.
static void* escuchar_cores(void* arg) {
    int socket_servidor = *((int*) arg);
    free(arg);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor);
        if (socket_cliente == -1) continue;

        int* p_cliente = malloc(sizeof(int));
        *p_cliente = socket_cliente;

        pthread_t hilo;
        pthread_create(&hilo, NULL, atender_core, p_cliente);
        pthread_detach(hilo);
    }
    return NULL;
}

// Atiende una conexión: recibe handshake, loguea el módulo, hace eco de mensaje de prueba.
static void* atender_core(void* arg) {
    int socket_cliente = *((int*) arg);
    free(arg);

    while (1) {
        op_code cop = recibir_operacion(socket_cliente);
        switch (cop) {
            case HANDSHAKE: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                t_id_modulo id;
                buffer_read(buffer, &id, sizeof(t_id_modulo));
                buffer_destroy(buffer);
                log_info(planificador_logger, "## Módulo: %s",
                         id == ID_CORE ? "CORE" : "DESCONOCIDO");
                break;
            }
            case MENSAJE: {
                char* texto = recibir_mensaje(socket_cliente);
                log_info(planificador_logger, "Mensaje recibido: %s", texto);
                free(texto);
                break;
            }
            case ERROR:
            case -1:
                log_info(planificador_logger, "Cliente desconectado.");
                close(socket_cliente);
                return NULL;
            default:
                log_warning(planificador_logger, "Operación desconocida: %d", cop);
                break;
        }
    }
    return NULL;
}
