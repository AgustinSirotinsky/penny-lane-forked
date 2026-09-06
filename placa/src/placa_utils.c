#include "placa_utils.h"
#include "main.h"

// --- Logger ---

t_log* iniciar_placa_logger(char* log_level) {
    t_log* logger = log_create("placa.log", "placa", 1, log_level_from_string(log_level));
    if (logger == NULL) {
        fprintf(stderr, "Error: no se pudo crear el archivo de log para Placa\n");
        exit(EXIT_FAILURE);
    }
    return logger;
}

// --- Conexiones y Servidor Multihilo ---

int iniciar_servidor_placa(t_config* config, t_log* logger) {
    char* puerto_escucha = config_get_string_value(config, "PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto_escucha, logger, "Servidor de la Placa");
    if (socket_servidor <= 0) {
        log_error(logger, "No se pudo iniciar el servidor de Placa en el puerto %s", puerto_escucha);
        return -1;
    }
    log_debug(logger, "Servidor de Placa iniciado exitosamente en el puerto %s", puerto_escucha);
    return socket_servidor;
}

void* escuchar_conexiones(void* arg) {
    int socket_servidor = *((int*) arg);
    free(arg);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor, placa_logger, "Nueva conexión en Placa");
        if (socket_cliente == -1) {
            continue;
        }

        int32_t id = handshake_servidor_id(socket_cliente, -1);

        char* nombre;
        switch (id) {
            case PLANIFICADOR:
                nombre = "PLANIFICADOR";
                break;
            case CORE:
                nombre = "CORE";
                break;
            case STORAGE:
                nombre = "STORAGE";
                break;
            case -1:
                log_warning(placa_logger, "Error en handshake, cerrando socket cliente");
                close(socket_cliente);
                continue;
            default:
                nombre = "DESCONOCIDO";
                break;
        }

        // Log obligatorio de conexión recibida
        log_info(placa_logger, "## Módulo: %s", nombre);

        t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
        cliente->socket = socket_cliente;
        cliente->modulo = (t_modulo) id;
        snprintf(cliente->nombre, sizeof(cliente->nombre), "%s", nombre);

        pthread_t hilo_cliente;
        if (pthread_create(&hilo_cliente, NULL, atender_cliente, cliente) != 0) {
            log_error(placa_logger, "Error al crear hilo para atender al cliente %s", nombre);
            close(socket_cliente);
            free(cliente);
            continue;
        }
        pthread_detach(hilo_cliente);
    }
    return NULL;
}

void* atender_cliente(void* arg) {
    t_cliente_placa* cliente = (t_cliente_placa*) arg;
    int socket_cliente = cliente->socket;

    while (1) {
        int cod_op;
        if (recv(socket_cliente, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(placa_logger, "Cliente %s desconectado de Placa.", cliente->nombre);
            close(socket_cliente);
            free(cliente);
            return NULL;
        }

        switch (cod_op) {
            case MENSAJE: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    if (buffer->stream != NULL && buffer->size > 0) {
                        char* mensaje = malloc(buffer->size + 1);
                        memcpy(mensaje, buffer->stream, buffer->size);
                        mensaje[buffer->size] = '\0';
                        log_info(placa_logger, "Mensaje recibido de %s: %s", cliente->nombre, mensaje);
                        free(mensaje);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PAQUETE: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    log_info(placa_logger, "Paquete recibido de %s (tamaño: %d bytes)", cliente->nombre, buffer->size);
                    int offset = 0;
                    while (offset + (int)sizeof(int) <= buffer->size) {
                        int tamanio = 0;
                        memcpy(&tamanio, buffer->stream + offset, sizeof(int));
                        offset += sizeof(int);
                        if (tamanio > 0 && offset + tamanio <= buffer->size) {
                            char* valor = malloc(tamanio + 1);
                            memcpy(valor, buffer->stream + offset, tamanio);
                            valor[tamanio] = '\0';
                            log_debug(placa_logger, "Dato del paquete de %s: %s", cliente->nombre, valor);
                            free(valor);
                            offset += tamanio;
                        } else {
                            break;
                        }
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            default:
                log_warning(placa_logger, "Operación desconocida recibida de %s: %d", cliente->nombre, cod_op);
                break;
        }
    }
    free(cliente);
    return NULL;
}
