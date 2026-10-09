#define _POSIX_C_SOURCE 200112L
#define _GNU_SOURCE
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <utils/utils.h>
#include <string.h>

t_config* iniciar_config(char* archivo) {
    t_config* nuevo_config = config_create(archivo);
    if (nuevo_config == NULL) {
        perror("Fallo al cargar el CONFIG");
        exit(EXIT_FAILURE);
    }
    return nuevo_config;
}

int crear_conexion(char* ip, char* puerto, t_log* logger) {
    struct addrinfo hints, *server_info = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    if (puerto == NULL || getaddrinfo(ip, puerto, &hints, &server_info) != 0 || server_info == NULL) {
        log_error(logger, "Error al resolver la dirección (getaddrinfo) para IP %s, Puerto %s",
                  ip ? ip : "NULL", puerto ? puerto : "NULL");
        return -1;
    }

    int socket_cliente = socket(server_info->ai_family, server_info->ai_socktype, server_info->ai_protocol);
    if (socket_cliente == -1) {
        log_error(logger, "Hubo un error al crear el socket");
        freeaddrinfo(server_info);
        return -1;
    }

    if (connect(socket_cliente, server_info->ai_addr, server_info->ai_addrlen) == -1) {
        log_error(logger, "Hubo un error al conectarse al servidor %s:%s",
                  ip ? ip : "NULL", puerto ? puerto : "NULL");
        freeaddrinfo(server_info);
        close(socket_cliente);
        return -1;
    }

    freeaddrinfo(server_info);
    return socket_cliente;
}

int iniciar_servidor(char* puerto, t_log* un_log, char* mensaje_server) {
    int socket_servidor;
    struct addrinfo hints, *servinfo = NULL;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    if (puerto == NULL || getaddrinfo(NULL, puerto, &hints, &servinfo) != 0 || servinfo == NULL) {
        log_error(un_log, "Error al resolver la dirección local para puerto %s", puerto ? puerto : "NULL");
        return -1;
    }

    socket_servidor = socket(servinfo->ai_family, servinfo->ai_socktype, servinfo->ai_protocol);
    if (socket_servidor == -1) {
        log_error(un_log, "Error al crear el socket de escucha del servidor");
        freeaddrinfo(servinfo);
        return -1;
    }

    int opt = 1;
    setsockopt(socket_servidor, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
    setsockopt(socket_servidor, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    if (bind(socket_servidor, servinfo->ai_addr, servinfo->ai_addrlen) == -1) {
        log_error(un_log, "Hay un fallo en el bind en el puerto %s", puerto ? puerto : "NULL");
        freeaddrinfo(servinfo);
        close(socket_servidor);
        return -1;
    }
    listen(socket_servidor, SOMAXCONN);

    freeaddrinfo(servinfo);
    log_trace(un_log, "Server: %s", mensaje_server);
    return socket_servidor;
}

int esperar_cliente(int socket_servidor, t_log* un_log, char* mensaje) {
    int socket_cliente = accept(socket_servidor, NULL, NULL);
    log_debug(un_log, "Se conecto un cliente! : %s", mensaje);
    return socket_cliente;
}

void liberar_conexion(int socket_conexion) {
    close(socket_conexion);
}

void enviar_handshake(int socket_conexion, t_modulo tipo) {
    int32_t handshake = 1;
    int32_t id_modulo = (int32_t) tipo;

    if (send(socket_conexion, &handshake, sizeof(int32_t), 0) <= 0) {
        return;
    }

    int32_t respuesta = -1;
    if (recv(socket_conexion, &respuesta, sizeof(int32_t), MSG_WAITALL) <= 0) {
        return;
    }

    if (respuesta == 0) {
        send(socket_conexion, &id_modulo, sizeof(int32_t), 0);
    }
}

int32_t handshake_servidor_id(int socket_conexion, int32_t id) {
    int32_t handshake = 0;
    int32_t resultOk = 0;
    int32_t resultError = -1;

    ssize_t bytes = recv(socket_conexion, &handshake, sizeof(int32_t), MSG_WAITALL);
    if (bytes <= 0 || handshake != 1) {
        send(socket_conexion, &resultError, sizeof(int32_t), 0);
        return -1;
    }
    send(socket_conexion, &resultOk, sizeof(int32_t), 0);

    bytes = recv(socket_conexion, &id, sizeof(int32_t), MSG_WAITALL);
    if (bytes <= 0) {
        return -1;
    }
    return id;
}

void* serializar_paquete(t_paquete* paquete, int bytes) {
    void* magic = malloc(bytes);
    int desplazamiento = 0;

    memcpy(magic + desplazamiento, &(paquete->codigo_operacion), sizeof(int));
    desplazamiento += sizeof(int);
    memcpy(magic + desplazamiento, &(paquete->buffer->size), sizeof(int));
    desplazamiento += sizeof(int);
    memcpy(magic + desplazamiento, paquete->buffer->stream, paquete->buffer->size);
    desplazamiento += paquete->buffer->size;

    return magic;
}

void crear_buffer(t_paquete* paquete) {
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 0;
    paquete->buffer->stream = NULL;
}

t_paquete* crear_paquete(void) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PAQUETE;
    crear_buffer(paquete);
    return paquete;
}

void agregar_a_paquete(t_paquete* paquete, void* valor, int tamanio) {
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->size + tamanio + sizeof(int));
    memcpy(paquete->buffer->stream + paquete->buffer->size, &tamanio, sizeof(int));
    memcpy(paquete->buffer->stream + paquete->buffer->size + sizeof(int), valor, tamanio);
    paquete->buffer->size += tamanio + sizeof(int);
}

void enviar_paquete(t_paquete* paquete, int socket_cliente) {
    int bytes = paquete->buffer->size + 2 * sizeof(int);
    void* a_enviar = serializar_paquete(paquete, bytes);
    send(socket_cliente, a_enviar, bytes, 0);
    free(a_enviar);
}

void enviar_mensaje(char* mensaje, int socket_cliente) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = MENSAJE;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = strlen(mensaje) + 1;
    paquete->buffer->stream = malloc(paquete->buffer->size);
    memcpy(paquete->buffer->stream, mensaje, paquete->buffer->size);

    int bytes = paquete->buffer->size + 2 * sizeof(int);
    void* a_enviar = serializar_paquete(paquete, bytes);
    send(socket_cliente, a_enviar, bytes, 0);

    free(a_enviar);
    eliminar_paquete(paquete);
}

void eliminar_paquete(t_paquete* paquete) {
    free(paquete->buffer->stream);
    free(paquete->buffer);
    free(paquete);
}

t_buffer* recibir_buffer(int socket_cliente) {
    t_buffer* buffer = malloc(sizeof(t_buffer));

    if (recv(socket_cliente, &(buffer->size), sizeof(int), MSG_WAITALL) > 0) {
        if (buffer->size > 0) {
            buffer->stream = malloc(buffer->size);
            if (recv(socket_cliente, buffer->stream, buffer->size, MSG_WAITALL) <= 0) {
                free(buffer->stream);
                free(buffer);
                return NULL;
            }
        } else {
            buffer->stream = NULL;
        }
        return buffer;
    }
    free(buffer);
    return NULL;
}

void eliminar_buffer(t_buffer* buffer) {
    if (buffer) {
        if (buffer->stream) free(buffer->stream);
        free(buffer);
    }
}

void enviar_despacho_job(int socket_core, const t_contexto_ejecucion* contexto) {
    uint32_t tam = 0;
    void* stream = serializar_contexto(contexto, &tam);

    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = DESPACHO_JOB;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = (int)tam;
    paquete->buffer->stream = stream;

    enviar_paquete(paquete, socket_core);
    eliminar_paquete(paquete);
}

void enviar_desalojo_job(int socket_planificador, const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo) {
    uint32_t tam = 0;
    void* stream = serializar_desalojo(contexto, motivo, &tam);

    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = DESALOJO_JOB;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = (int)tam;
    paquete->buffer->stream = stream;

    enviar_paquete(paquete, socket_planificador);
    eliminar_paquete(paquete);
}

void enviar_fetch_instruccion(int socket_placa, uint32_t jid, uint32_t pc) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = FETCH_INSTRUCCION;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 2 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &pc, sizeof(uint32_t));

    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);
}

bool deserializar_fetch_instruccion(const void* stream, uint32_t size, uint32_t* jid, uint32_t* pc) {
    if (stream == NULL || size < 2 * sizeof(uint32_t) || jid == NULL || pc == NULL) {
        return false;
    }
    memcpy(jid, stream, sizeof(uint32_t));
    memcpy(pc, (const char*)stream + sizeof(uint32_t), sizeof(uint32_t));
    return true;
}

void enviar_respuesta_instruccion(int socket_core, const char* instruccion) {
    const char* str = (instruccion != NULL) ? instruccion : "";
    int len = (int)strlen(str) + 1;

    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = RESPUESTA_INSTRUCCION;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = len;
    paquete->buffer->stream = malloc(len);
    memcpy(paquete->buffer->stream, str, len);

    enviar_paquete(paquete, socket_core);
    eliminar_paquete(paquete);
}

char* recibir_respuesta_instruccion(int socket) {
    int cod_op = 0;
    if (recv(socket, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
        return NULL;
    }
    if (cod_op != RESPUESTA_INSTRUCCION) {
        return NULL;
    }
    t_buffer* buffer = recibir_buffer(socket);
    if (buffer == NULL) {
        return NULL;
    }
    char* instruccion = malloc(buffer->size + 1);
    if (buffer->stream != NULL && buffer->size > 0) {
        memcpy(instruccion, buffer->stream, buffer->size);
    }
    instruccion[buffer->size] = '\0';
    eliminar_buffer(buffer);
    return instruccion;
}

void enviar_creacion_job(int socket_placa, uint32_t jid, const char* path_script) {
    const char* path = (path_script != NULL) ? path_script : "";
    uint32_t len = (uint32_t)strlen(path) + 1;
    uint32_t total_size = sizeof(uint32_t) + sizeof(uint32_t) + len;

    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = CREACION_JOB;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = (int)total_size;
    paquete->buffer->stream = malloc(total_size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &len, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + 2 * sizeof(uint32_t), path, len);

    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);
}

bool deserializar_creacion_job(const void* stream, uint32_t size, uint32_t* jid, char** path_script) {
    if (stream == NULL || size < 2 * sizeof(uint32_t) || jid == NULL || path_script == NULL) {
        return false;
    }
    memcpy(jid, stream, sizeof(uint32_t));
    uint32_t len = 0;
    memcpy(&len, (const char*)stream + sizeof(uint32_t), sizeof(uint32_t));
    if (size < 2 * sizeof(uint32_t) + len) {
        return false;
    }
    *path_script = malloc(len + 1);
    memcpy(*path_script, (const char*)stream + 2 * sizeof(uint32_t), len);
    (*path_script)[len] = '\0';
    return true;
}

void enviar_interrupcion(int socket_core, uint32_t jid) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = INTERRUPCION;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(uint32_t);
    paquete->buffer->stream = malloc(sizeof(uint32_t));
    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));

    enviar_paquete(paquete, socket_core);
    eliminar_paquete(paquete);
}
