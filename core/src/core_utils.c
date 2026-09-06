#include "core_utils.h"

// --- Validación y Logger ---

bool es_numero_valido(const char* str) {
    if (str == NULL || *str == '\0') {
        return false;
    }
    for (int i = 0; str[i] != '\0'; i++) {
        if (!isdigit((unsigned char)str[i])) {
            return false;
        }
    }
    return true;
}

t_log* iniciar_core_logger(char* id_core, char* log_level) {
    char nombre_archivo[64];
    snprintf(nombre_archivo, sizeof(nombre_archivo), "core_%s.log", id_core);

    char nombre_proceso[64];
    snprintf(nombre_proceso, sizeof(nombre_proceso), "core_%s", id_core);

    t_log* logger = log_create(nombre_archivo, nombre_proceso, 1, log_level_from_string(log_level));
    if (logger == NULL) {
        fprintf(stderr, "Error al crear el archivo de log %s\n", nombre_archivo);
        exit(EXIT_FAILURE);
    }
    return logger;
}

// --- Conexiones de Red ---

int conectar_a_planificador(t_config* config, t_log* logger) {
    char* ip = config_get_string_value(config, "IP_PLANIFICADOR");
    char* puerto = config_get_string_value(config, "PUERTO_PLANIFICADOR");

    int socket_planificador = crear_conexion(ip, puerto, logger);
    if (socket_planificador == -1) {
        log_error(logger, "No se pudo establecer conexión con el Planificador en %s:%s", ip, puerto);
        return -1;
    }

    enviar_handshake(socket_planificador, CORE);
    log_info(logger, "## Conectado a Planificador exitosamente");
    return socket_planificador;
}

int conectar_a_placa(t_config* config, t_log* logger) {
    char* ip = config_get_string_value(config, "IP_PLACA");
    char* puerto = config_get_string_value(config, "PUERTO_PLACA");

    int socket_placa = crear_conexion(ip, puerto, logger);
    if (socket_placa == -1) {
        log_warning(logger, "No se pudo conectar a la Placa en %s:%s (módulo no disponible actualmente).", ip, puerto);
        return -1;
    }

    enviar_handshake(socket_placa, CORE);
    log_info(logger, "## Conectado a Placa exitosamente");
    return socket_placa;
}

void enviar_paquete_prueba(int socket_destino, char* id_core, char* nombre_destino, t_log* logger) {
    char mensaje[128];
    snprintf(mensaje, sizeof(mensaje), "hola desde Core ID %s", id_core);

    enviar_mensaje(mensaje, socket_destino);
    log_debug(logger, "Paquete de prueba enviado a %s: '%s'", nombre_destino, mensaje);
}
