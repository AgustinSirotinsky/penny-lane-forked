#include "core_utils.h"

// --- Configuración y Validación ---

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

t_core_config* cargar_core_config(char* path) {
    t_config* raw = iniciar_config(path);
    t_core_config* cfg = malloc(sizeof(t_core_config));
    cfg->config_raw = raw;
    cfg->log_level = config_get_string_value(raw, "LOG_LEVEL");
    cfg->ip_planificador = config_get_string_value(raw, "IP_PLANIFICADOR");
    cfg->puerto_planificador = config_get_string_value(raw, "PUERTO_PLANIFICADOR");
    cfg->ip_placa = config_get_string_value(raw, "IP_PLACA");
    cfg->puerto_placa = config_get_string_value(raw, "PUERTO_PLACA");
    return cfg;
}

void destruir_core_config(t_core_config* config) {
    if (config != NULL) {
        if (config->config_raw != NULL) {
            config_destroy(config->config_raw);
        }
        free(config);
    }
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

int conectar_a_planificador(t_core_config* config, t_log* logger) {
    int socket_planificador = crear_conexion(config->ip_planificador, config->puerto_planificador, logger);
    if (socket_planificador == -1) {
        log_error(logger, "No se pudo establecer conexión con el Planificador en %s:%s",
                  config->ip_planificador, config->puerto_planificador);
        return -1;
    }

    enviar_handshake(socket_planificador, CORE);
    log_info(logger, "## Conectado a Planificador exitosamente");
    return socket_planificador;
}

int conectar_a_placa(t_core_config* config, t_log* logger) {
    int socket_placa = crear_conexion(config->ip_placa, config->puerto_placa, logger);
    if (socket_placa == -1) {
        log_warning(logger, "No se pudo conectar a la Placa en %s:%s (módulo no disponible actualmente).",
                    config->ip_placa, config->puerto_placa);
        return -1;
    }

    enviar_handshake(socket_placa, CORE);
    log_info(logger, "## Conectado a Placa exitosamente");
    return socket_placa;
}

void enviar_paquete_prueba(int socket_planificador, char* id_core, t_log* logger) {
    char mensaje[128];
    snprintf(mensaje, sizeof(mensaje), "Saludos desde Core ID %s", id_core);

    enviar_mensaje(mensaje, socket_planificador);
    log_debug(logger, "Paquete de prueba enviado al Planificador: '%s'", mensaje);
}
