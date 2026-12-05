#include "main.h"
#include <signal.h>
#include "servicios.h"

t_config* planificador_config = NULL;
t_log*    planificador_logger = NULL;
char* LOG_LEVEL = NULL;
char* ALGORITMO_PLANIFICACION = NULL;
int GRADO_MULTIPROGRAMACION = 4;
double ESTIMACION_INICIAL = 10000.0;
double HRRN_ALFA = 0.5;
int RR_QUANTUM = 1500;
int socket_placa = -1;
pthread_mutex_t mutex_socket_placa = PTHREAD_MUTEX_INITIALIZER;
int socket_storage = -1;
pthread_mutex_t mutex_socket_storage = PTHREAD_MUTEX_INITIALIZER;

static volatile sig_atomic_t server_activo = 1;
static int socket_servidor_global = -1;
static pthread_t hilo_conexiones_global;

static void manejar_sigint(int sig) {
    (void)sig;
    server_activo = 0;
    if (socket_servidor_global != -1) {
        close(socket_servidor_global);
        socket_servidor_global = -1;
    }
    pthread_cancel(hilo_conexiones_global);
}

static int   conectar_a_modulo(char* ip, char* puerto, char* nombre);
static void* escuchar_cores(void* arg);
static void* atender_core(void* arg);

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, manejar_sigint);

    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Config] [Path Job Inicial]\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    char* path_job_inicial = argv[2];

    planificador_config = iniciar_config(path_config);
    if (planificador_config == NULL) {
        fprintf(stderr, "Error: no se pudo abrir la configuración %s\n", path_config);
        return EXIT_FAILURE;
    }

    LOG_LEVEL = config_has_property(planificador_config, "LOG_LEVEL")
        ? config_get_string_value(planificador_config, "LOG_LEVEL")
        : "INFO";
    ALGORITMO_PLANIFICACION = config_has_property(planificador_config, "ALGORITMO_PLANIFICACION")
        ? config_get_string_value(planificador_config, "ALGORITMO_PLANIFICACION")
        : "FIFO";

    GRADO_MULTIPROGRAMACION = config_has_property(planificador_config, "GRADO_MULTIPROGRAMACION")
        ? config_get_int_value(planificador_config, "GRADO_MULTIPROGRAMACION")
        : 4;

    ESTIMACION_INICIAL = config_has_property(planificador_config, "ESTIMACION_INICIAL")
        ? config_get_double_value(planificador_config, "ESTIMACION_INICIAL")
        : 10000.0;

    HRRN_ALFA = config_has_property(planificador_config, "HRRN_ALFA")
        ? config_get_double_value(planificador_config, "HRRN_ALFA")
        : 0.5;

    RR_QUANTUM = config_has_property(planificador_config, "RR_QUANTUM")
        ? config_get_int_value(planificador_config, "RR_QUANTUM")
        : 1500;

    planificador_logger = log_create("planificador.log", "planificador", 1,
                                     log_level_from_string(LOG_LEVEL));
    if (planificador_logger == NULL) {
        fprintf(stderr, "Error: no se pudo crear el logger\n");
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }
    log_debug(planificador_logger, "Iniciando planificador... Job inicial: %s", path_job_inicial);

    // 1 & 2. Inicializar colas de estados y semáforos de sincronización
    inicializar_colas_estados(GRADO_MULTIPROGRAMACION);
    inicializar_planificador_corto_plazo();
    //Inicializar las colas y hilos de Servicios Propios (Loader, Labeler y Logger)
    inicializar_servicios();

    // 3. Crear e iniciar el hilo del Planificador de Largo Plazo
    if (iniciar_planificador_largo_plazo(ESTIMACION_INICIAL) != 0) {
        log_error(planificador_logger, "Error al iniciar el hilo del planificador de largo plazo");
        destruir_servicios();
        destruir_planificador_corto_plazo();
        destruir_colas_estados();
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }

    // Iniciar el hilo del Planificador de Corto Plazo (FIFO)
    if (iniciar_hilo_planificador_corto_plazo() != 0) {
        log_error(planificador_logger, "Error al iniciar el hilo del planificador de corto plazo");
        detener_planificador_largo_plazo();
        destruir_servicios();
        destruir_planificador_corto_plazo();
        destruir_colas_estados();
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }

    // 4. Inicialización del Job 0 y encolado en cola_new
    t_pcb* pcb_0 = pcb_create(0, path_job_inicial, ESTIMACION_INICIAL);
    if (pcb_0 == NULL) {
        log_error(planificador_logger, "Error al crear el PCB del Job inicial 0");
        detener_planificador_corto_plazo();
        detener_planificador_largo_plazo();
        destruir_servicios();
        destruir_planificador_corto_plazo();
        destruir_colas_estados();
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }

    pthread_mutex_lock(&mutex_cola_new);
    queue_push(cola_new, pcb_0);
    pthread_mutex_unlock(&mutex_cola_new);

    log_info(planificador_logger, "## (%u) Se crea el Job - Estado: NEW", pcb_0->jid);

    // Conexiones salientes hacia Placa y Storage
    socket_placa = conectar_a_modulo(config_get_string_value(planificador_config, "IP_PLACA"),
                                     config_get_string_value(planificador_config, "PUERTO_PLACA"),
                                     "PLACA");
    if (socket_placa != -1) {
        planificador_notificar_creacion_job_placa(pcb_0->jid, pcb_0->path_script);
    }
    sem_post(&sem_jobs_en_new);

    socket_storage = conectar_a_modulo(config_get_string_value(planificador_config, "IP_STORAGE"),
                                       config_get_string_value(planificador_config, "PUERTO_STORAGE"),
                                       "STORAGE");

    // Servidor multihilo para escuchar Cores
    char* puerto_escucha = config_get_string_value(planificador_config, "PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto_escucha, planificador_logger,
                                           "Servidor del planificador");
    if (socket_servidor <= 0) {
        log_error(planificador_logger, "No se pudo iniciar el servidor en el puerto %s", puerto_escucha);
        detener_planificador_largo_plazo();
        destruir_servicios();
        destruir_colas_estados();
        if (socket_placa != -1) liberar_conexion(socket_placa);
        if (socket_storage != -1) liberar_conexion(socket_storage);
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }
    socket_servidor_global = socket_servidor;
    log_debug(planificador_logger, "Servidor del planificador iniciado en puerto %s", puerto_escucha);

    int* p_socket = malloc(sizeof(int));
    if (p_socket == NULL) {
        log_error(planificador_logger, "Error al asignar memoria para p_socket");
        close(socket_servidor);
        detener_planificador_largo_plazo();
        destruir_servicios();
        destruir_colas_estados();
        if (socket_placa != -1) liberar_conexion(socket_placa);
        if (socket_storage != -1) liberar_conexion(socket_storage);
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }
    *p_socket = socket_servidor;

    if (pthread_create(&hilo_conexiones_global, NULL, escuchar_cores, p_socket) != 0) {
        perror("error al crear hilo de escucha");
        free(p_socket);
        close(socket_servidor);
        detener_planificador_largo_plazo();
        destruir_servicios();
        destruir_colas_estados();
        if (socket_placa != -1) liberar_conexion(socket_placa);
        if (socket_storage != -1) liberar_conexion(socket_storage);
        log_destroy(planificador_logger);
        config_destroy(planificador_config);
        return EXIT_FAILURE;
    }

    pthread_join(hilo_conexiones_global, NULL);

    if (socket_servidor_global != -1) {
        close(socket_servidor_global);
        socket_servidor_global = -1;
    }

    detener_planificador_corto_plazo();
    detener_planificador_largo_plazo();
    destruir_servicios();
    destruir_planificador_corto_plazo();
    destruir_colas_estados();

    if (socket_placa != -1) {
        liberar_conexion(socket_placa);
        socket_placa = -1;
    }
    if (socket_storage != -1) {
        liberar_conexion(socket_storage);
        socket_storage = -1;
    }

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

    while (server_activo) {
        int socket_cliente = esperar_cliente(socket_servidor, planificador_logger, "Nueva conexión");
        if (socket_cliente == -1) {
            if (!server_activo) {
                break;
            }
            continue;
        }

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

        if (id == CORE) {
            planificador_registrar_core(socket_cliente);
        } else {
            int* p_cliente = malloc(sizeof(int));
            if (p_cliente == NULL) {
                log_error(planificador_logger, "Error de memoria al aceptar cliente");
                close(socket_cliente);
                continue;
            }
            *p_cliente = socket_cliente;

            pthread_t hilo;
            pthread_create(&hilo, NULL, atender_core, p_cliente);
            pthread_detach(hilo);
        }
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
