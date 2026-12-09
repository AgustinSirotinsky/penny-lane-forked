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
    if (paquete->buffer->size > 0 && paquete->buffer->stream != NULL) {
        memcpy(magic + desplazamiento, paquete->buffer->stream, paquete->buffer->size);
        desplazamiento += paquete->buffer->size;
    }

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

void enviar_desalojo_job_con_parametro(int socket_planificador, const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t parametro) {
    uint32_t tam = 0;
    void* stream = serializar_desalojo_con_parametro(contexto, motivo, parametro, &tam);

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

// --- Helpers de Serialización / Deserialización Primitiva ---

void buffer_empaquetar_uint32(t_buffer* buffer, uint32_t valor) {
    if (buffer == NULL) return;
    buffer->stream = realloc(buffer->stream, buffer->size + sizeof(uint32_t));
    memcpy((char*)buffer->stream + buffer->size, &valor, sizeof(uint32_t));
    buffer->size += sizeof(uint32_t);
}

bool buffer_desempaquetar_uint32(const void* stream, uint32_t size, uint32_t* offset, uint32_t* valor) {
    if (stream == NULL || offset == NULL || valor == NULL) return false;
    if (*offset + sizeof(uint32_t) > size) return false;
    memcpy(valor, (const char*)stream + *offset, sizeof(uint32_t));
    *offset += sizeof(uint32_t);
    return true;
}

void buffer_empaquetar_int32(t_buffer* buffer, int32_t valor) {
    if (buffer == NULL) return;
    buffer->stream = realloc(buffer->stream, buffer->size + sizeof(int32_t));
    memcpy((char*)buffer->stream + buffer->size, &valor, sizeof(int32_t));
    buffer->size += sizeof(int32_t);
}

bool buffer_desempaquetar_int32(const void* stream, uint32_t size, uint32_t* offset, int32_t* valor) {
    if (stream == NULL || offset == NULL || valor == NULL) return false;
    if (*offset + sizeof(int32_t) > size) return false;
    memcpy(valor, (const char*)stream + *offset, sizeof(int32_t));
    *offset += sizeof(int32_t);
    return true;
}

void buffer_empaquetar_string(t_buffer* buffer, const char* str) {
    if (buffer == NULL) return;
    const char* s = (str != NULL) ? str : "";
    uint32_t len = (uint32_t)strlen(s) + 1;
    buffer_empaquetar_uint32(buffer, len);
    buffer->stream = realloc(buffer->stream, buffer->size + len);
    memcpy((char*)buffer->stream + buffer->size, s, len);
    buffer->size += len;
}

bool buffer_desempaquetar_string(const void* stream, uint32_t size, uint32_t* offset, char** str) {
    if (stream == NULL || offset == NULL || str == NULL) return false;
    uint32_t len = 0;
    if (!buffer_desempaquetar_uint32(stream, size, offset, &len)) return false;
    if (*offset + len > size) return false;
    *str = malloc(len);
    memcpy(*str, (const char*)stream + *offset, len);
    (*str)[len - 1] = '\0';
    *offset += len;
    return true;
}

void buffer_empaquetar_bytes(t_buffer* buffer, const void* datos, uint32_t tamanio) {
    if (buffer == NULL) return;
    if (datos == NULL || tamanio == 0) return;
    buffer->stream = realloc(buffer->stream, buffer->size + tamanio);
    memcpy((char*)buffer->stream + buffer->size, datos, tamanio);
    buffer->size += tamanio;
}

bool buffer_desempaquetar_bytes(const void* stream, uint32_t size, uint32_t* offset, void* destino, uint32_t tamanio) {
    if (stream == NULL || offset == NULL || destino == NULL) return false;
    if (*offset + tamanio > size) return false;
    memcpy(destino, (const char*)stream + *offset, tamanio);
    *offset += tamanio;
    return true;
}

bool buffer_desempaquetar_bytes_alloc(const void* stream, uint32_t size, uint32_t* offset, void** destino, uint32_t tamanio) {
    if (stream == NULL || offset == NULL || destino == NULL) return false;
    if (*offset + tamanio > size) return false;
    *destino = malloc(tamanio);
    memcpy(*destino, (const char*)stream + *offset, tamanio);
    *offset += tamanio;
    return true;
}

// Helper interno: Lee uint32 soportando tanto formato directo como formato agregar_a_paquete (con prefijo int tamanio)
static bool leer_campo_uint32(const void* stream, uint32_t size, uint32_t* offset, uint32_t* valor) {
    if (stream == NULL || offset == NULL || valor == NULL || *offset >= size) return false;

    if (*offset + sizeof(int) + sizeof(uint32_t) <= size) {
        int tamanio_campo = 0;
        memcpy(&tamanio_campo, (const char*)stream + *offset, sizeof(int));
        if (tamanio_campo == (int)sizeof(uint32_t)) {
            *offset += sizeof(int);
            memcpy(valor, (const char*)stream + *offset, sizeof(uint32_t));
            *offset += sizeof(uint32_t);
            return true;
        }
    }

    if (*offset + sizeof(uint32_t) <= size) {
        memcpy(valor, (const char*)stream + *offset, sizeof(uint32_t));
        *offset += sizeof(uint32_t);
        return true;
    }
    return false;
}

// Helper interno: Lee int32 soportando tanto formato directo como formato agregar_a_paquete
static bool leer_campo_int32(const void* stream, uint32_t size, uint32_t* offset, int32_t* valor) {
    if (stream == NULL || offset == NULL || valor == NULL || *offset >= size) return false;

    if (*offset + sizeof(int) + sizeof(int32_t) <= size) {
        int tamanio_campo = 0;
        memcpy(&tamanio_campo, (const char*)stream + *offset, sizeof(int));
        if (tamanio_campo == (int)sizeof(int32_t)) {
            *offset += sizeof(int);
            memcpy(valor, (const char*)stream + *offset, sizeof(int32_t));
            *offset += sizeof(int32_t);
            return true;
        }
    }

    if (*offset + sizeof(int32_t) <= size) {
        memcpy(valor, (const char*)stream + *offset, sizeof(int32_t));
        *offset += sizeof(int32_t);
        return true;
    }
    return false;
}

// --- Protocolo Placa ---

// Helper interno: lee [a][b] cuando el pedido llega en formato plano (8 bytes justos).
// Va antes que leer_campo_uint32, que con un primer campo == 4 lo confunde con el prefijo de agregar_a_paquete.
static bool leer_dos_uint32_planos(const void* stream, uint32_t size, uint32_t* a, uint32_t* b) {
    if (stream == NULL || a == NULL || b == NULL || size != 2 * sizeof(uint32_t)) return false;
    memcpy(a, stream, sizeof(uint32_t));
    memcpy(b, (const char*)stream + sizeof(uint32_t), sizeof(uint32_t));
    return true;
}

void enviar_placa_asignar_espacio(int socket, uint32_t jid, uint32_t tamanio) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_ASIGNAR_ESPACIO;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 2 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &tamanio, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_asignar_espacio(const void* stream, uint32_t size, uint32_t* jid, uint32_t* tamanio) {
    if (leer_dos_uint32_planos(stream, size, jid, tamanio)) return true;

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, tamanio)) return false;
    return true;
}

void enviar_placa_respuesta_asignar(int socket, uint32_t direccion_logica) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_ASIGNAR;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(uint32_t);
    paquete->buffer->stream = malloc(sizeof(uint32_t));

    memcpy(paquete->buffer->stream, &direccion_logica, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_asignar(const void* stream, uint32_t size, uint32_t* direccion_logica) {
    uint32_t offset = 0;
    return leer_campo_uint32(stream, size, &offset, direccion_logica);
}

void enviar_placa_liberar_espacio(int socket, uint32_t jid, uint32_t direccion_logica) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_LIBERAR_ESPACIO;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 2 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &direccion_logica, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_liberar_espacio(const void* stream, uint32_t size, uint32_t* jid, uint32_t* direccion_logica) {
    if (leer_dos_uint32_planos(stream, size, jid, direccion_logica)) return true;

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, direccion_logica)) return false;
    return true;
}

void enviar_placa_respuesta_liberar(int socket, int32_t status) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_LIBERAR;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_liberar(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}

void enviar_placa_obtener_marco(int socket, uint32_t jid, uint32_t nro_pagina) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_OBTENER_MARCO;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 2 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &nro_pagina, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_obtener_marco(const void* stream, uint32_t size, uint32_t* jid, uint32_t* nro_pagina) {
    if (leer_dos_uint32_planos(stream, size, jid, nro_pagina)) return true;

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, nro_pagina)) return false;
    return true;
}

void enviar_placa_respuesta_marco(int socket, int32_t nro_marco) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_MARCO;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &nro_marco, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_marco(const void* stream, uint32_t size, int32_t* nro_marco) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, nro_marco);
}

void enviar_placa_carga_pagina(int socket, uint32_t jid, uint32_t nro_pagina) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_CARGA_PAGINA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 2 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &nro_pagina, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_carga_pagina(const void* stream, uint32_t size, uint32_t* jid, uint32_t* nro_pagina) {
    if (leer_dos_uint32_planos(stream, size, jid, nro_pagina)) return true;

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, nro_pagina)) return false;
    return true;
}

void enviar_placa_respuesta_carga(int socket, int32_t status) {
    // Para compatibilidad con clientes que esperan tanto paquete como raw int:
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_CARGA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_carga(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}

void enviar_placa_leer_memoria(int socket, uint32_t jid, uint32_t dir_fisica, uint32_t tamanio) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_LEER_MEMORIA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 3 * sizeof(uint32_t);
    paquete->buffer->stream = malloc(paquete->buffer->size);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &dir_fisica, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + 2 * sizeof(uint32_t), &tamanio, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_leer_memoria(const void* stream, uint32_t size, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio) {
    if (jid == NULL || dir_fisica == NULL || tamanio == NULL || stream == NULL) return false;

    if (size == 3 * sizeof(uint32_t)) {
        memcpy(jid, stream, sizeof(uint32_t));
        memcpy(dir_fisica, (const char*)stream + sizeof(uint32_t), sizeof(uint32_t));
        memcpy(tamanio, (const char*)stream + 2 * sizeof(uint32_t), sizeof(uint32_t));
        return true;
    }

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, dir_fisica)) return false;
    if (!leer_campo_uint32(stream, size, &offset, tamanio)) return false;
    return true;
}

void enviar_placa_respuesta_leer(int socket, const void* datos, uint32_t tamanio) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_LEER;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = (int)tamanio;
    paquete->buffer->stream = malloc(tamanio > 0 ? tamanio : 1);
    if (datos != NULL && tamanio > 0) {
        memcpy(paquete->buffer->stream, datos, tamanio);
    }

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_leer(const void* stream, uint32_t size, void** datos, uint32_t* tamanio) {
    if (datos == NULL || tamanio == NULL) return false;
    *tamanio = size;
    if (size == 0) {
        *datos = NULL;
        return true;
    }
    *datos = malloc(size);
    if (*datos == NULL) return false;
    memcpy(*datos, stream, size);
    return true;
}

void enviar_placa_escribir_memoria(int socket, uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, const void* datos) {
    uint32_t total = 3 * sizeof(uint32_t) + tamanio;
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_ESCRIBIR_MEMORIA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = (int)total;
    paquete->buffer->stream = malloc(total);

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + sizeof(uint32_t), &dir_fisica, sizeof(uint32_t));
    memcpy((char*)paquete->buffer->stream + 2 * sizeof(uint32_t), &tamanio, sizeof(uint32_t));
    if (datos != NULL && tamanio > 0) {
        memcpy((char*)paquete->buffer->stream + 3 * sizeof(uint32_t), datos, tamanio);
    }

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_escribir_memoria(const void* stream, uint32_t size, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio, void** datos) {
    if (datos == NULL || jid == NULL || dir_fisica == NULL || tamanio == NULL || stream == NULL) return false;

    // 1. Detección de formato plano enviado por enviar_placa_escribir_memoria
    if (size >= 3 * sizeof(uint32_t)) {
        uint32_t cand_tam = 0;
        memcpy(&cand_tam, (const char*)stream + 2 * sizeof(uint32_t), sizeof(uint32_t));
        if (size == 3 * sizeof(uint32_t) + cand_tam) {
            memcpy(jid, stream, sizeof(uint32_t));
            memcpy(dir_fisica, (const char*)stream + sizeof(uint32_t), sizeof(uint32_t));
            *tamanio = cand_tam;
            *datos = malloc(cand_tam > 0 ? cand_tam : 1);
            if (*datos == NULL) return false;
            if (cand_tam > 0) {
                memcpy(*datos, (const char*)stream + 3 * sizeof(uint32_t), cand_tam);
            }
            return true;
        }
    }

    uint32_t offset = 0;
    if (!leer_campo_uint32(stream, size, &offset, jid)) return false;
    if (!leer_campo_uint32(stream, size, &offset, dir_fisica)) return false;
    if (!leer_campo_uint32(stream, size, &offset, tamanio)) return false;

    // Si viene empaquetado con agregar_a_paquete, los datos tendrán un prefijo int de longitud
    if (offset + sizeof(int) + *tamanio <= size) {
        int tamanio_campo = 0;
        memcpy(&tamanio_campo, (const char*)stream + offset, sizeof(int));
        if (tamanio_campo == (int)*tamanio) {
            offset += sizeof(int);
        }
    }

    if (offset + *tamanio > size) return false;

    *datos = malloc(*tamanio > 0 ? *tamanio : 1);
    if (*datos == NULL) return false;
    if (*tamanio > 0) {
        memcpy(*datos, (const char*)stream + offset, *tamanio);
    }
    return true;
}

void enviar_placa_respuesta_escribir(int socket, int32_t status) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_ESCRIBIR;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_escribir(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}

void enviar_placa_deslockeo_paginas(int socket, uint32_t jid) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_DESLOCKEO_PAGINAS;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(uint32_t);
    paquete->buffer->stream = malloc(sizeof(uint32_t));

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_deslockeo_paginas(const void* stream, uint32_t size, uint32_t* jid) {
    uint32_t offset = 0;
    return leer_campo_uint32(stream, size, &offset, jid);
}

void enviar_placa_respuesta_deslockeo(int socket, int32_t status) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_DESLOCKEO;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_deslockeo(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}

bool deserializar_interrupcion(const void* stream, uint32_t size, uint32_t* jid) {
    uint32_t offset = 0;
    return leer_campo_uint32(stream, size, &offset, jid);
}

void enviar_placa_obtener_tam_pagina(int socket) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_OBTENER_TAM_PAGINA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = 0;
    paquete->buffer->stream = NULL;

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

void enviar_placa_respuesta_tam_pagina(int socket, uint32_t tam_pagina) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_RESPUESTA_TAM_PAGINA;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(uint32_t);
    paquete->buffer->stream = malloc(sizeof(uint32_t));

    memcpy(paquete->buffer->stream, &tam_pagina, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_respuesta_tam_pagina(const void* stream, uint32_t size, uint32_t* tam_pagina) {
    uint32_t offset = 0;
    return leer_campo_uint32(stream, size, &offset, tam_pagina);
}

void enviar_placa_finalizar_job(int socket, uint32_t jid) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = PLACA_FINALIZAR_JOB;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(uint32_t);
    paquete->buffer->stream = malloc(sizeof(uint32_t));

    memcpy(paquete->buffer->stream, &jid, sizeof(uint32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_placa_finalizar_job(const void* stream, uint32_t size, uint32_t* jid) {
    uint32_t offset = 0;
    return leer_campo_uint32(stream, size, &offset, jid);
}

// --- Protocolo Storage ---

// Planificador -> Storage: [nombre (string)] [tamanio (uint32)] [contenido (tamanio bytes)]
void enviar_storage_guardar_checkpoint(int socket, const char* nombre, const void* contenido, uint32_t tamanio) {
    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_string(&buffer, nombre);
    buffer_empaquetar_uint32(&buffer, tamanio);
    buffer_empaquetar_bytes(&buffer, contenido, tamanio);

    t_paquete paquete = {
        .codigo_operacion = STORAGE_GUARDAR_CHECKPOINT,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, socket);
    free(buffer.stream);
}

// nombre y contenido se devuelven con malloc
bool deserializar_storage_guardar_checkpoint(const void* stream, uint32_t size, char** nombre, void** contenido, uint32_t* tamanio) {
    if (nombre == NULL || contenido == NULL || tamanio == NULL) return false;
    *nombre = NULL;
    *contenido = NULL;

    uint32_t offset = 0;
    if (!buffer_desempaquetar_string(stream, size, &offset, nombre)) return false;

    // El contenido tiene que ocupar exactamente lo que queda del buffer
    if (!buffer_desempaquetar_uint32(stream, size, &offset, tamanio) ||
        offset + *tamanio != size ||
        !buffer_desempaquetar_bytes_alloc(stream, size, &offset, contenido, *tamanio)) {
        free(*nombre);
        *nombre = NULL;
        return false;
    }
    return true;
}

// Storage -> Planificador: OPERACION_OK u OPERACION_ERROR
void enviar_storage_respuesta_guardar(int socket, int32_t status) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = STORAGE_RESPUESTA_GUARDAR;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_storage_respuesta_guardar(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}
// Pedido Planificador -> Storage que solo lleva el nombre del checkpoint (Eliminar / Cargar): [nombre (string)]
static void enviar_pedido_nombre(int socket, op_code codigo, const char* nombre) {
    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_string(&buffer, nombre);

    t_paquete paquete = {
        .codigo_operacion = codigo,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, socket);
    free(buffer.stream);
}

// nombre se devuelve con malloc
static bool deserializar_pedido_nombre(const void* stream, uint32_t size, char** nombre) {
    if (nombre == NULL) return false;
    *nombre = NULL;

    uint32_t offset = 0;
    if (!buffer_desempaquetar_string(stream, size, &offset, nombre)) return false;
    // El nombre tiene que ocupar exactamente todo el buffer
    if (offset != size) {
        free(*nombre);
        *nombre = NULL;
        return false;
    }
    return true;
}

void enviar_storage_eliminar_checkpoint(int socket, const char* nombre) {
    enviar_pedido_nombre(socket, STORAGE_ELIMINAR_CHECKPOINT, nombre);
}

bool deserializar_storage_eliminar_checkpoint(const void* stream, uint32_t size, char** nombre) {
    return deserializar_pedido_nombre(stream, size, nombre);
}
// Storage -> Planificador: status (t_storage_eliminar_status)
void enviar_storage_respuesta_eliminar(int socket, int32_t status) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = STORAGE_RESPUESTA_ELIMINAR;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size = sizeof(int32_t);
    paquete->buffer->stream = malloc(sizeof(int32_t));

    memcpy(paquete->buffer->stream, &status, sizeof(int32_t));

    enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
}

bool deserializar_storage_respuesta_eliminar(const void* stream, uint32_t size, int32_t* status) {
    uint32_t offset = 0;
    return leer_campo_int32(stream, size, &offset, status);
}
void enviar_storage_cargar_checkpoint(int socket, const char* nombre) {
    enviar_pedido_nombre(socket, STORAGE_CARGAR_CHECKPOINT, nombre);
}

bool deserializar_storage_cargar_checkpoint(const void* stream, uint32_t size, char** nombre) {
    return deserializar_pedido_nombre(stream, size, nombre);
}

// Storage -> Planificador: [status (int32)] [tamanio (uint32)] [contenido (tamanio bytes)]
// Si status no es STORAGE_OK, tamanio es 0 y no hay contenido
void enviar_storage_respuesta_cargar(int socket, int32_t status, const void* contenido, uint32_t tamanio) {
    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_int32(&buffer, status);
    buffer_empaquetar_uint32(&buffer, tamanio);
    buffer_empaquetar_bytes(&buffer, contenido, tamanio);

    t_paquete paquete = {
        .codigo_operacion = STORAGE_RESPUESTA_CARGAR,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, socket);
    free(buffer.stream);
}

// contenido se devuelve con malloc
bool deserializar_storage_respuesta_cargar(const void* stream, uint32_t size, int32_t* status, void** contenido, uint32_t* tamanio) {
    if (status == NULL || contenido == NULL || tamanio == NULL) return false;
    *contenido = NULL;

    uint32_t offset = 0;
    // El contenido tiene que ocupar exactamente lo que queda del buffer
    return buffer_desempaquetar_int32(stream, size, &offset, status)
        && buffer_desempaquetar_uint32(stream, size, &offset, tamanio)
        && offset + *tamanio == size
        && buffer_desempaquetar_bytes_alloc(stream, size, &offset, contenido, *tamanio);
}

void enviar_syscall_bloqueante(int socket_planificador,
                               t_syscall_tipo tipo,
                               const t_contexto_ejecucion* contexto,
                               const char* nombre,
                               uint32_t tamanio,
                               const t_rango_direccion_fisica* rangos,
                               uint32_t cant_rangos) {
    if (socket_planificador < 0 || contexto == NULL) {
        return;
    }

    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_uint32(&buffer, (uint32_t)tipo);
    buffer_empaquetar_bytes(&buffer, contexto, sizeof(t_contexto_ejecucion));
    buffer_empaquetar_string(&buffer, nombre != NULL ? nombre : "");
    buffer_empaquetar_uint32(&buffer, tamanio);
    buffer_empaquetar_uint32(&buffer, cant_rangos);
    for (uint32_t i = 0; i < cant_rangos; i++) {
        buffer_empaquetar_uint32(&buffer, rangos != NULL ? rangos[i].direccion_fisica : 0);
        buffer_empaquetar_uint32(&buffer, rangos != NULL ? rangos[i].tamanio : 0);
    }

    t_paquete paquete = {
        .codigo_operacion = SYSCALL_BLOQUEANTE,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, socket_planificador);
    free(buffer.stream);
}

bool deserializar_syscall_bloqueante(const void* stream,
                                     uint32_t size,
                                     t_syscall_tipo* tipo_out,
                                     t_contexto_ejecucion* contexto_out,
                                     char** nombre_out,
                                     uint32_t* tamanio_out,
                                     t_rango_direccion_fisica** rangos_out,
                                     uint32_t* cant_rangos_out) {
    if (stream == NULL || tipo_out == NULL || contexto_out == NULL ||
        nombre_out == NULL || tamanio_out == NULL || rangos_out == NULL || cant_rangos_out == NULL) {
        return false;
    }

    *nombre_out = NULL;
    *rangos_out = NULL;
    *cant_rangos_out = 0;

    uint32_t offset = 0;
    uint32_t tipo_u32 = 0;
    if (!buffer_desempaquetar_uint32(stream, size, &offset, &tipo_u32) ||
        !buffer_desempaquetar_bytes(stream, size, &offset, contexto_out, sizeof(t_contexto_ejecucion))) {
        return false;
    }
    *tipo_out = (t_syscall_tipo)tipo_u32;

    char* nombre = NULL;
    uint32_t tamanio = 0;
    uint32_t cant_rangos = 0;
    if (!buffer_desempaquetar_string(stream, size, &offset, &nombre) ||
        !buffer_desempaquetar_uint32(stream, size, &offset, &tamanio) ||
        !buffer_desempaquetar_uint32(stream, size, &offset, &cant_rangos) ||
        cant_rangos > (size - offset) / (2 * sizeof(uint32_t)) ||
        offset + cant_rangos * 2 * sizeof(uint32_t) != size) {
        free(nombre);
        return false;
    }

    t_rango_direccion_fisica* rangos = NULL;
    if (cant_rangos > 0) {
        rangos = calloc(cant_rangos, sizeof(t_rango_direccion_fisica));
        if (rangos == NULL) {
            free(nombre);
            return false;
        }
        for (uint32_t i = 0; i < cant_rangos; i++) {
            uint32_t df = 0;
            uint32_t tam = 0;
            if (!buffer_desempaquetar_uint32(stream, size, &offset, &df) ||
                !buffer_desempaquetar_uint32(stream, size, &offset, &tam)) {
                free(nombre);
                free(rangos);
                return false;
            }
            rangos[i].direccion_fisica = df;
            rangos[i].tamanio = tam;
        }
    }

    *nombre_out = nombre;
    *tamanio_out = tamanio;
    *rangos_out = rangos;
    *cant_rangos_out = cant_rangos;
    return true;
}

