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
            case FETCH_INSTRUCCION: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t pc = 0;
                    if (deserializar_fetch_instruccion(buffer->stream, buffer->size, &jid, &pc)) {
                        char* instruccion = placa_obtener_instruccion(jid, pc);
                        log_info(placa_logger, "## JID: %u - Obtener instrucción: %u - Instrucción: %s",
                                 jid, pc, instruccion);
                        enviar_respuesta_instruccion(socket_cliente, instruccion);
                        free(instruccion);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case CREACION_JOB: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    char* path_script = NULL;
                    if (deserializar_creacion_job(buffer->stream, buffer->size, &jid, &path_script)) {
                        placa_registrar_job(jid, path_script);
                        memoria_registrar_job(jid);
                        log_info(placa_logger, "## JID: %u - Job Creado", jid);
                        free(path_script);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_ASIGNAR_ESPACIO: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t tamanio = 0;
                    if (deserializar_placa_asignar_espacio(buffer->stream, buffer->size, &jid, &tamanio)) {
                        uint32_t dir_logica = memoria_asignar_espacio(jid, tamanio);
                        enviar_placa_respuesta_asignar(socket_cliente, dir_logica);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_LIBERAR_ESPACIO: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t dir_logica = 0;
                    if (deserializar_placa_liberar_espacio(buffer->stream, buffer->size, &jid, &dir_logica)) {
                        bool ok = memoria_liberar_espacio(jid, dir_logica);
                        int32_t status = ok ? OPERACION_OK : OPERACION_ERROR;
                        enviar_placa_respuesta_liberar(socket_cliente, status);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_OBTENER_MARCO: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t nro_pagina = 0;
                    if (deserializar_placa_obtener_marco(buffer->stream, buffer->size, &jid, &nro_pagina)) {
                        int32_t nro_marco = memoria_obtener_marco_mmu(jid, nro_pagina);
                        enviar_placa_respuesta_marco(socket_cliente, nro_marco);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_CARGA_PAGINA: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t nro_pagina = 0;
                    if (deserializar_placa_carga_pagina(buffer->stream, buffer->size, &jid, &nro_pagina)) {
                        bool ok = memoria_cargar_pagina(jid, nro_pagina);
                        enviar_placa_respuesta_carga(socket_cliente, ok ? OPERACION_OK : OPERACION_ERROR);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_LEER_MEMORIA: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t dir_fisica = 0;
                    uint32_t tamanio = 0;
                    if (deserializar_placa_leer_memoria(buffer->stream, buffer->size, &jid, &dir_fisica, &tamanio)) {
                        void* datos = malloc(tamanio > 0 ? tamanio : 1);
                        if (datos != NULL && memoria_leer_fisica(jid, dir_fisica, tamanio, datos)) {
                            enviar_placa_respuesta_leer(socket_cliente, datos, tamanio);
                        } else {
                            enviar_placa_respuesta_leer(socket_cliente, NULL, 0);
                        }
                        free(datos);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_ESCRIBIR_MEMORIA: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    uint32_t dir_fisica = 0;
                    uint32_t tamanio = 0;
                    void* datos = NULL;
                    if (deserializar_placa_escribir_memoria(buffer->stream, buffer->size, &jid, &dir_fisica, &tamanio, &datos)) {
                        bool ok = memoria_escribir_fisica(jid, dir_fisica, tamanio, datos);
                        enviar_placa_respuesta_escribir(socket_cliente, ok ? OPERACION_OK : OPERACION_ERROR);
                        free(datos);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_DESLOCKEO_PAGINAS: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    if (deserializar_placa_deslockeo_paginas(buffer->stream, buffer->size, &jid)) {
                        bool ok = memoria_deslockear_paginas_job(jid);
                        enviar_placa_respuesta_deslockeo(socket_cliente, ok ? OPERACION_OK : OPERACION_ERROR);
                        log_debug(placa_logger, "## JID: %u - Páginas deslockeadas", jid);
                    }
                    eliminar_buffer(buffer);
                }
                break;
            }
            case PLACA_OBTENER_TAM_PAGINA: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    eliminar_buffer(buffer);
                }
                uint32_t tam_pagina = memoria_usuario_get_tam_pagina();
                if (tam_pagina == 0 && placa_config != NULL && config_has_property(placa_config, "TAM_PAGINA")) {
                    tam_pagina = (uint32_t) config_get_int_value(placa_config, "TAM_PAGINA");
                }
                enviar_placa_respuesta_tam_pagina(socket_cliente, tam_pagina);
                log_debug(placa_logger, "Enviado tamaño de página (%u) a %s", tam_pagina, cliente->nombre);
                break;
            }
            case PLACA_FINALIZAR_JOB: {
                t_buffer* buffer = recibir_buffer(socket_cliente);
                if (buffer != NULL) {
                    uint32_t jid = 0;
                    if (deserializar_placa_finalizar_job(buffer->stream, buffer->size, &jid)) {
                        memoria_finalizar_job(jid);
                        placa_desregistrar_job(jid);
                        log_info(placa_logger, "## JID: %u - Job Finalizado y recursos liberados", jid);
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

// --- Gestión de Scripts e Instrucciones ---

static t_dictionary* scripts_por_jid = NULL;
static pthread_mutex_t mutex_scripts = PTHREAD_MUTEX_INITIALIZER;

void placa_inicializar_estructuras(void) {
    pthread_mutex_lock(&mutex_scripts);
    if (scripts_por_jid == NULL) {
        scripts_por_jid = dictionary_create();
    }
    pthread_mutex_unlock(&mutex_scripts);

    uint32_t tam_memoria = 4096;
    uint32_t tam_pagina = 64;
    const char* path_offload = "/home/utnso/offload.dat";
    uint32_t tam_offload = 65536;
    uint32_t retardo_offload = 100;
    const char* algoritmo_reemplazo = "CLOCK-M";
    uint32_t retardo_memoria = 10;

    if (placa_config != NULL) {
        if (config_has_property(placa_config, "TAM_MEMORIA")) {
            tam_memoria = (uint32_t) config_get_int_value(placa_config, "TAM_MEMORIA");
        }
        if (config_has_property(placa_config, "TAM_PAGINA")) {
            tam_pagina = (uint32_t) config_get_int_value(placa_config, "TAM_PAGINA");
        }
        if (config_has_property(placa_config, "PATH_OFFLOAD")) {
            path_offload = config_get_string_value(placa_config, "PATH_OFFLOAD");
        }
        if (config_has_property(placa_config, "TAM_OFFLOAD")) {
            tam_offload = (uint32_t) config_get_int_value(placa_config, "TAM_OFFLOAD");
        }
        if (config_has_property(placa_config, "RETARDO_OFFLOAD")) {
            retardo_offload = (uint32_t) config_get_int_value(placa_config, "RETARDO_OFFLOAD");
        }
        if (config_has_property(placa_config, "ALGORITMO_REEMPLAZO")) {
            algoritmo_reemplazo = config_get_string_value(placa_config, "ALGORITMO_REEMPLAZO");
        }
        if (config_has_property(placa_config, "RETARDO_MEMORIA")) {
            retardo_memoria = (uint32_t) config_get_int_value(placa_config, "RETARDO_MEMORIA");
        }
    }

    memoria_usuario_inicializar(tam_memoria, tam_pagina);
    memoria_usuario_set_algoritmo_reemplazo(algoritmo_reemplazo);
    memoria_usuario_set_retardo_memoria(retardo_memoria);
    offload_inicializar(path_offload, tam_offload, tam_pagina, retardo_offload);
}

void placa_destruir_estructuras(void) {
    pthread_mutex_lock(&mutex_scripts);
    if (scripts_por_jid != NULL) {
        dictionary_destroy_and_destroy_elements(scripts_por_jid, free);
        scripts_por_jid = NULL;
    }
    pthread_mutex_unlock(&mutex_scripts);

    offload_destruir();
    memoria_usuario_destruir();
}

void placa_registrar_job(uint32_t jid, const char* path_script) {
    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&mutex_scripts);
    if (scripts_por_jid == NULL) {
        scripts_por_jid = dictionary_create();
    }
    char* prev = dictionary_remove(scripts_por_jid, key);
    if (prev != NULL) {
        free(prev);
    }
    dictionary_put(scripts_por_jid, key, strdup(path_script != NULL ? path_script : ""));
    pthread_mutex_unlock(&mutex_scripts);
}

void placa_desregistrar_job(uint32_t jid) {
    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&mutex_scripts);
    if (scripts_por_jid != NULL) {
        char* prev = dictionary_remove(scripts_por_jid, key);
        if (prev != NULL) {
            free(prev);
        }
    }
    pthread_mutex_unlock(&mutex_scripts);
}

static char* placa_resolver_path_script(uint32_t jid) {
    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    char* script_registrado = NULL;
    pthread_mutex_lock(&mutex_scripts);
    if (scripts_por_jid != NULL) {
        char* val = dictionary_get(scripts_por_jid, key);
        if (val != NULL && strlen(val) > 0) {
            script_registrado = strdup(val);
        }
    }
    pthread_mutex_unlock(&mutex_scripts);

    char* path_base = NULL;
    if (placa_config != NULL && config_has_property(placa_config, "PATH_INSTRUCCIONES")) {
        path_base = config_get_string_value(placa_config, "PATH_INSTRUCCIONES");
    }

    if (script_registrado != NULL) {
        if (access(script_registrado, R_OK) == 0) {
            return script_registrado;
        }

        if (path_base != NULL) {
            char buffer[512];
            size_t len_base = strlen(path_base);
            if (len_base > 0 && path_base[len_base - 1] == '/') {
                snprintf(buffer, sizeof(buffer), "%s%s", path_base, script_registrado);
            } else {
                snprintf(buffer, sizeof(buffer), "%s/%s", path_base, script_registrado);
            }
            if (access(buffer, R_OK) == 0) {
                free(script_registrado);
                return strdup(buffer);
            }
        }
        return script_registrado;
    }

    if (path_base != NULL) {
        char buffer[512];
        size_t len_base = strlen(path_base);
        const char* sep = (len_base > 0 && path_base[len_base - 1] == '/') ? "" : "/";

        snprintf(buffer, sizeof(buffer), "%s%sjob_%u.asm", path_base, sep, jid);
        if (access(buffer, R_OK) == 0) return strdup(buffer);

        snprintf(buffer, sizeof(buffer), "%s%sjob%u.asm", path_base, sep, jid);
        if (access(buffer, R_OK) == 0) return strdup(buffer);

        snprintf(buffer, sizeof(buffer), "%s%s%u.asm", path_base, sep, jid);
        if (access(buffer, R_OK) == 0) return strdup(buffer);

        snprintf(buffer, sizeof(buffer), "%s%sjob_%u.asm", path_base, sep, jid);
        return strdup(buffer);
    }

    char buffer[128];
    snprintf(buffer, sizeof(buffer), "/home/utnso/scripts/job_%u.asm", jid);
    return strdup(buffer);
}

char* placa_obtener_instruccion(uint32_t jid, uint32_t pc) {
    char* path_archivo = placa_resolver_path_script(jid);
    FILE* f = fopen(path_archivo, "r");
    if (f == NULL) {
        log_warning(placa_logger, "No se pudo abrir el archivo de pseudocódigo '%s' para JID %u", path_archivo, jid);
        free(path_archivo);
        return strdup("EXIT");
    }
    free(path_archivo);

    char* linea = NULL;
    size_t len = 0;
    uint32_t linea_actual = 0;
    char* instruccion_encontrada = NULL;

    while (getline(&linea, &len, f) != -1) {
        if (linea_actual == pc) {
            size_t l = strlen(linea);
            while (l > 0 && (linea[l - 1] == '\n' || linea[l - 1] == '\r')) {
                linea[--l] = '\0';
            }
            string_trim(&linea);
            instruccion_encontrada = strdup(linea);
            break;
        }
        linea_actual++;
    }

    free(linea);
    fclose(f);

    if (instruccion_encontrada == NULL) {
        instruccion_encontrada = strdup("EXIT");
    }

    return instruccion_encontrada;
}
