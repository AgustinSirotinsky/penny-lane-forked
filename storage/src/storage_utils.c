#include "storage_utils.h"
#include "main.h"


t_log* iniciar_storage_logger(char* log_level) {
    t_log* logger = log_create("storage.log", "storage", 1, log_level_from_string(log_level));
    if (logger == NULL) {
        fprintf(stderr, "Error: no se pudo crear el archivo de log para Storage\n");
        exit(EXIT_FAILURE);
    }
    return logger;
}


int iniciar_servidor_storage(t_config* config, t_log* logger) {
    char* puerto_escucha = config_get_string_value(config, "PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto_escucha, logger, "Servidor del Storage");
    if (socket_servidor <= 0) {
        log_error(logger, "No se pudo iniciar el servidor de Storage en el puerto %s", puerto_escucha);
        return -1;
    }
    log_debug(logger, "Servidor de Storage iniciado exitosamente en el puerto %s", puerto_escucha);
    return socket_servidor;
}

void* escuchar_conexiones(void* arg) {
    int socket_servidor = *((int*) arg);
    free(arg);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor, storage_logger, "Nueva conexión en Storage");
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
            case PLACA:
                nombre = "PLACA";
                break;
            case -1:
                log_warning(storage_logger, "Error en handshake, cerrando socket cliente");
                close(socket_cliente);
                continue;
            default:
                nombre = "DESCONOCIDO";
                break;
        }

        log_info(storage_logger, "## Módulo: %s", nombre);

        t_cliente_storage* cliente = malloc(sizeof(t_cliente_storage));
        cliente->socket = socket_cliente;
        cliente->modulo = (t_modulo) id;
        snprintf(cliente->nombre, sizeof(cliente->nombre), "%s", nombre);

        pthread_t hilo_cliente;
        if (pthread_create(&hilo_cliente, NULL, atender_cliente, cliente) != 0) {
            log_error(storage_logger, "Error al crear hilo para atender al cliente %s", nombre);
            close(socket_cliente);
            free(cliente);
            continue;
        }
        pthread_detach(hilo_cliente);
    }
    return NULL;
}

// Traduce el resultado del FS al status que se le responde al Planificador
static int32_t status_storage(t_fs_resultado resultado) {
    switch (resultado) {
        case FS_OK:              return STORAGE_OK;
        case FS_ERROR_NO_EXISTE: return STORAGE_NO_EXISTE;
        default:                 return STORAGE_ERROR;
    }
}

void* atender_cliente(void* arg) {
    t_cliente_storage* cliente = (t_cliente_storage*) arg;
    int socket_cliente = cliente->socket;

    while (1) {
        int cod_op;
        if (recv(socket_cliente, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(storage_logger, "Cliente %s desconectado de Storage.", cliente->nombre);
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
                        log_info(storage_logger, "Mensaje recibido de %s: %s", cliente->nombre, mensaje);
                        free(mensaje);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PAQUETE: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    log_info(storage_logger, "Paquete recibido de %s (tamaño: %d bytes)", cliente->nombre, buffer->size);
                    int offset = 0;
                    while (offset + (int)sizeof(int) <= buffer->size) {
                        int tamanio = 0;
                        memcpy(&tamanio, buffer->stream + offset, sizeof(int));
                        offset += sizeof(int);
                        if (tamanio > 0 && offset + tamanio <= buffer->size) {
                            char* valor = malloc(tamanio + 1);
                            memcpy(valor, buffer->stream + offset, tamanio);
                            valor[tamanio] = '\0';
                            log_debug(storage_logger, "Dato del paquete de %s: %s", cliente->nombre, valor);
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
            case STORAGE_GUARDAR_CHECKPOINT: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    char* nombre = NULL;
                    void* contenido = NULL;
                    uint32_t tamanio = 0;
                    if (deserializar_storage_guardar_checkpoint(buffer->stream, buffer->size, &nombre, &contenido, &tamanio)) {
                        // fs_guardar ya loguea la solicitud, los errores (sin espacio / directorio lleno) y el guardado completado
                        t_fs_resultado resultado = fs_guardar(storage_fs, nombre, contenido, tamanio);
                        enviar_storage_respuesta_guardar(socket_cliente, resultado == FS_OK ? OPERACION_OK : OPERACION_ERROR);
                        free(nombre);
                        free(contenido);
                    } else {
                        // Se responde igual para que el Planificador no quede bloqueado esperando
                        log_error(storage_logger, "Paquete de guardar checkpoint mal formado recibido de %s", cliente->nombre);
                        enviar_storage_respuesta_guardar(socket_cliente, OPERACION_ERROR);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case STORAGE_ELIMINAR_CHECKPOINT: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    char* nombre = NULL;
                    if (deserializar_storage_eliminar_checkpoint(buffer->stream, buffer->size, &nombre)) {
                        // fs_eliminar ya loguea la solicitud, el "no existe" y la eliminación completada
                        enviar_storage_respuesta_eliminar(socket_cliente, status_storage(fs_eliminar(storage_fs, nombre)));
                        free(nombre);
                    } else {
                        log_error(storage_logger, "Paquete de eliminar checkpoint mal formado recibido de %s", cliente->nombre);
                        enviar_storage_respuesta_eliminar(socket_cliente, STORAGE_ERROR);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case STORAGE_CARGAR_CHECKPOINT: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    char* nombre = NULL;
                    if (deserializar_storage_cargar_checkpoint(buffer->stream, buffer->size, &nombre)) {
                        // fs_cargar ya loguea la solicitud, el "no existe" y la carga completada
                        void* contenido = NULL;
                        uint32_t leidos = 0;
                        int32_t status = status_storage(
                            fs_cargar(storage_fs, nombre, FS_CARGAR_TODO, &contenido, &leidos, NULL));
                        enviar_storage_respuesta_cargar(socket_cliente, status, contenido,
                                                        status == STORAGE_OK ? leidos : 0);
                        free(contenido);
                        free(nombre);
                    } else {
                        // Se responde igual para que el Planificador no quede bloqueado esperando
                        log_error(storage_logger, "Paquete de cargar checkpoint mal formado recibido de %s", cliente->nombre);
                        enviar_storage_respuesta_cargar(socket_cliente, STORAGE_ERROR, NULL, 0);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            default:
                log_warning(storage_logger, "Operación desconocida recibida de %s: %d", cliente->nombre, cod_op);
                break;
        }
    }
    free(cliente);
    return NULL;
}
