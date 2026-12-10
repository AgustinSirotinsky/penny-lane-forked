#include "planificador_corto_plazo.h"
#include "colas_estados.h"
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/time.h>
#include <unistd.h>
#include <limits.h>

//int RR_QUANTUM = 1500; (ya esta definida en el main.c)

pthread_t       hilo_planificador_corto_plazo;
t_queue*        cores_libres = NULL;
pthread_mutex_t mutex_cores_libres;
sem_t           sem_cores_disponibles;

static volatile bool corto_plazo_activo = false;
static int           proximo_core_id = 1;
static pthread_mutex_t mutex_core_id = PTHREAD_MUTEX_INITIALIZER;
static inline int64_t obtener_timestamp_actual_ms(void);

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condicion;
    uint64_t siguiente_ticket;
    uint64_t ticket_en_servicio;
} t_cola_servicio;

static t_cola_servicio servicio_loader = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .condicion = PTHREAD_COND_INITIALIZER
};
static t_cola_servicio servicio_labeler = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .condicion = PTHREAD_COND_INITIALIZER
};
static t_cola_servicio servicio_logger = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
    .condicion = PTHREAD_COND_INITIALIZER
};

static uint64_t reservar_turno_servicio(t_cola_servicio* servicio) {
    pthread_mutex_lock(&servicio->mutex);
    uint64_t ticket = servicio->siguiente_ticket++;
    pthread_mutex_unlock(&servicio->mutex);
    return ticket;
}

static void esperar_turno_servicio(t_cola_servicio* servicio, uint64_t ticket) {
    pthread_mutex_lock(&servicio->mutex);
    while (ticket != servicio->ticket_en_servicio) {
        pthread_cond_wait(&servicio->condicion, &servicio->mutex);
    }
    pthread_mutex_unlock(&servicio->mutex);
}

static void finalizar_turno_servicio(t_cola_servicio* servicio) {
    pthread_mutex_lock(&servicio->mutex);
    servicio->ticket_en_servicio++;
    pthread_cond_broadcast(&servicio->condicion);
    pthread_mutex_unlock(&servicio->mutex);
}

static void devolver_job_a_ready(t_pcb* pcb) {
    pthread_mutex_lock(&mutex_cola_exec);
    list_remove_element(cola_exec->elements, pcb);
    pthread_mutex_unlock(&mutex_cola_exec);

    pcb->estado = ESTADO_READY;
    pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();
    pthread_mutex_lock(&mutex_cola_ready);
    queue_push(cola_ready, pcb);
    pthread_mutex_unlock(&mutex_cola_ready);
    log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado READY", pcb->jid);
    sem_post(&sem_jobs_en_ready);
}
static bool cargar_pagina_en_placa(uint32_t jid, uint32_t nro_pagina) {
    if (socket_placa < 0) {
        log_error(planificador_logger, "No se puede cargar página: Placa no está conectada");
        return false;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    enviar_placa_carga_pagina(socket_placa, jid, nro_pagina);

    int cod_op = 0;
    bool cargada = false;
    if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) != (ssize_t)sizeof(cod_op)) {
        log_error(planificador_logger, "Error al recibir respuesta de Placa al cargar JID %u página %u",
                  jid, nro_pagina);
    } else if (cod_op != PLACA_RESPUESTA_CARGA) {
        log_error(planificador_logger, "Respuesta inesperada de Placa al cargar página: %d", cod_op);
    } else {
        t_buffer* buffer = recibir_buffer(socket_placa);
        if (buffer == NULL) {
            log_error(planificador_logger, "Respuesta vacía de Placa al cargar JID %u página %u",
                      jid, nro_pagina);
        } else {
            int32_t status = OPERACION_ERROR;
            if (deserializar_placa_respuesta_carga(buffer->stream, (uint32_t)buffer->size, &status) &&
                status == OPERACION_OK) {
                cargada = true;
            } else {
                log_error(planificador_logger, "Placa no pudo cargar JID %u página %u",
                          jid, nro_pagina);
            }
            eliminar_buffer(buffer);
        }
    }

    pthread_mutex_unlock(&mutex_socket_placa);
    return cargada;
}
static bool deslockear_paginas_en_placa(uint32_t jid) {
    if (socket_placa < 0) {
        log_error(planificador_logger, "No se pueden deslockear páginas del Job %u: Placa no está conectada", jid);
        return false;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    enviar_placa_deslockeo_paginas(socket_placa, jid);

    int cod_op = 0;
    bool deslockeadas = false;
    if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) != (ssize_t)sizeof(cod_op)) {
        log_error(planificador_logger, "Error al recibir respuesta de Placa al deslockear JID %u", jid);
    } else if (cod_op != PLACA_RESPUESTA_DESLOCKEO) {
        log_error(planificador_logger, "Respuesta inesperada de Placa al deslockear páginas: %d", cod_op);
    } else {
        t_buffer* buffer = recibir_buffer(socket_placa);
        if (buffer == NULL) {
            log_error(planificador_logger, "Respuesta vacía de Placa al deslockear JID %u", jid);
        } else {
            int32_t status = OPERACION_ERROR;
            if (deserializar_placa_respuesta_deslockeo(buffer->stream, (uint32_t)buffer->size, &status) &&
                status == OPERACION_OK) {
                deslockeadas = true;
            } else {
                log_error(planificador_logger, "Placa no pudo deslockear las páginas del Job %u", jid);
            }
            eliminar_buffer(buffer);
        }
    }

    pthread_mutex_unlock(&mutex_socket_placa);
    if (deslockeadas) {
        log_info(planificador_logger, "## (%u) - Deslockeo de páginas", jid);
    }
    return deslockeadas;
}

static bool ejecutar_syscall_memoria_placa(t_syscall_tipo tipo,
                                          uint32_t jid,
                                          uint32_t valor,
                                          uint32_t* resultado) {
    if (socket_placa < 0) {
        log_error(planificador_logger, "No se puede atender syscall de memoria: Placa no está conectada");
        return false;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    int cod_op = 0;
    bool ok = false;
    if (tipo == SYSCALL_TIPO_ALLOC) {
        enviar_placa_asignar_espacio(socket_placa, jid, valor);
        if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) == (ssize_t)sizeof(cod_op) &&
            cod_op == PLACA_RESPUESTA_ASIGNAR) {
            t_buffer* respuesta = recibir_buffer(socket_placa);
            uint32_t direccion_logica = 0;
            ok = respuesta != NULL &&
                deserializar_placa_respuesta_asignar(respuesta->stream,
                                                      (uint32_t)respuesta->size,
                                                      &direccion_logica) &&
                direccion_logica != UINT32_MAX;
            if (respuesta != NULL) eliminar_buffer(respuesta);
            if (ok && resultado != NULL) *resultado = direccion_logica;
        } else {
            log_error(planificador_logger, "Respuesta inválida de Placa al asignar memoria al Job %u", jid);
        }
    } else if (tipo == SYSCALL_TIPO_FREE) {
        enviar_placa_liberar_espacio(socket_placa, jid, valor);
        if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) == (ssize_t)sizeof(cod_op) &&
            cod_op == PLACA_RESPUESTA_LIBERAR) {
            t_buffer* respuesta = recibir_buffer(socket_placa);
            int32_t status = OPERACION_ERROR;
            ok = respuesta != NULL &&
                deserializar_placa_respuesta_liberar(respuesta->stream,
                                                      (uint32_t)respuesta->size, &status) &&
                status == OPERACION_OK;
            if (respuesta != NULL) eliminar_buffer(respuesta);
        } else {
            log_error(planificador_logger, "Respuesta inválida de Placa al liberar memoria del Job %u", jid);
        }
    }
    pthread_mutex_unlock(&mutex_socket_placa);
    return ok;
}

static void responder_syscall_no_bloqueante(int socket_core, int32_t status, uint32_t resultado) {
    t_buffer buffer = { .size = 0, .stream = NULL };
    buffer_empaquetar_int32(&buffer, status);
    buffer_empaquetar_uint32(&buffer, resultado);
    t_paquete paquete = {
        .codigo_operacion = SYSCALL_RESPUESTA,
        .buffer = &buffer
    };
    enviar_paquete(&paquete, socket_core);
    free(buffer.stream);
}

static bool procesar_syscall_no_bloqueante(t_pcb* pcb, t_core* core) {
    t_buffer* buffer = recibir_buffer(core->socket);
    uint32_t tipo_u32 = 0;
    uint32_t jid = 0;
    uint32_t valor = 0;
    uint32_t offset = 0;
    char* path_script = NULL;
    bool request_ok = buffer != NULL &&
        buffer_desempaquetar_uint32(buffer->stream, (uint32_t)buffer->size, &offset, &tipo_u32) &&
        buffer_desempaquetar_uint32(buffer->stream, (uint32_t)buffer->size, &offset, &jid) &&
        buffer_desempaquetar_uint32(buffer->stream, (uint32_t)buffer->size, &offset, &valor) &&
        buffer_desempaquetar_string(buffer->stream, (uint32_t)buffer->size, &offset, &path_script) &&
        offset == (uint32_t)buffer->size &&
        jid == pcb->jid &&
        (tipo_u32 == SYSCALL_TIPO_INIT_JOB || tipo_u32 == SYSCALL_TIPO_ALLOC ||
         tipo_u32 == SYSCALL_TIPO_FREE) &&
        (tipo_u32 != SYSCALL_TIPO_INIT_JOB || (path_script != NULL && path_script[0] != '\0'));
    if (buffer != NULL) eliminar_buffer(buffer);

    bool ok = false;
    uint32_t resultado = 0;
    if (request_ok) {
        t_syscall_tipo tipo = (t_syscall_tipo)tipo_u32;
        pcb->cant_syscalls++;
        if (tipo == SYSCALL_TIPO_INIT_JOB) {
            log_info(planificador_logger, "## (%u) - Solicitó syscall: INIT_JOB", pcb->jid);
            uint32_t nuevo_jid = planificador_crear_job(path_script);
            ok = nuevo_jid != UINT32_MAX;
            
        } else {
            log_info(planificador_logger, "## (%u) - Solicitó syscall: %s", pcb->jid,
                     tipo == SYSCALL_TIPO_ALLOC ? "ALLOC" : "FREE");
            ok = ejecutar_syscall_memoria_placa(tipo, jid, valor, &resultado);
            if (ok) {
                if (tipo == SYSCALL_TIPO_ALLOC) {
                    pcb->memoria_dinamica_actual += valor;
                    if (pcb->memoria_dinamica_actual > pcb->max_memoria_dinamica) {
                        pcb->max_memoria_dinamica = pcb->memoria_dinamica_actual;
                    }
                } else if (tipo == SYSCALL_TIPO_FREE) {
                    pcb->memoria_dinamica_actual = (pcb->memoria_dinamica_actual >= valor)
                        ? (pcb->memoria_dinamica_actual - valor)
                        : 0;
                }
            }
        }
    } else {
        log_error(planificador_logger, "Solicitud de syscall no bloqueante inválida desde Core %d", core->id);
    }

    free(path_script);
    responder_syscall_no_bloqueante(core->socket,
                                    ok ? OPERACION_OK : OPERACION_ERROR,
                                    resultado);
    return request_ok;
}

static bool escribir_datos_en_placa(uint32_t jid,
                                    const t_rango_direccion_fisica* rangos,
                                    uint32_t cant_rangos,
                                    const void* datos,
                                    uint32_t tamanio) {
    uint64_t bytes_rangos = 0;
    for (uint32_t i = 0; i < cant_rangos; i++) {
        bytes_rangos += rangos[i].tamanio;
    }
    if (bytes_rangos != tamanio || (tamanio > 0 && datos == NULL) || socket_placa < 0) {
        log_error(planificador_logger, "Rangos físicos inválidos para escribir memoria del Job %u", jid);
        return false;
    }

    bool ok = true;
    uint32_t offset = 0;
    pthread_mutex_lock(&mutex_socket_placa);
    for (uint32_t i = 0; i < cant_rangos && ok; i++) {
        log_info(planificador_logger,
                 "## (%u) - Escritura - Dirección Física: %u - Tamaño: %u",
                 jid, rangos[i].direccion_fisica, rangos[i].tamanio);
        enviar_placa_escribir_memoria(socket_placa, jid, rangos[i].direccion_fisica,
                                      rangos[i].tamanio, (const char*)datos + offset);
        int cod_op = 0;
        if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) != (ssize_t)sizeof(cod_op) ||
            cod_op != PLACA_RESPUESTA_ESCRIBIR) {
            log_error(planificador_logger, "Respuesta inválida de Placa al escribir memoria del Job %u", jid);
            ok = false;
            break;
        }

        t_buffer* respuesta = recibir_buffer(socket_placa);
        int32_t status = OPERACION_ERROR;
        if (respuesta == NULL ||
            !deserializar_placa_respuesta_escribir(respuesta->stream,
                                                   respuesta != NULL ? (uint32_t)respuesta->size : 0,
                                                   &status) ||
            status != OPERACION_OK) {
            log_error(planificador_logger, "Placa rechazó escritura de memoria del Job %u", jid);
            ok = false;
        }
        eliminar_buffer(respuesta);
        offset += rangos[i].tamanio;
    }
    pthread_mutex_unlock(&mutex_socket_placa);
    return ok;
}

static bool leer_datos_de_placa(uint32_t jid,
                                const t_rango_direccion_fisica* rangos,
                                uint32_t cant_rangos,
                                void* datos,
                                uint32_t tamanio) {
    uint64_t bytes_rangos = 0;
    for (uint32_t i = 0; i < cant_rangos; i++) bytes_rangos += rangos[i].tamanio;
    if (bytes_rangos != tamanio || (tamanio > 0 && datos == NULL) || socket_placa < 0) {
        log_error(planificador_logger, "Rangos físicos inválidos para leer memoria del Job %u", jid);
        return false;
    }

    bool ok = true;
    uint32_t offset = 0;
    pthread_mutex_lock(&mutex_socket_placa);
    for (uint32_t i = 0; i < cant_rangos && ok; i++) {
        log_info(planificador_logger,
                 "## (%u) - Lectura - Dirección Física: %u - Tamaño: %u",
                 jid, rangos[i].direccion_fisica, rangos[i].tamanio);
        enviar_placa_leer_memoria(socket_placa, jid, rangos[i].direccion_fisica, rangos[i].tamanio);
        int cod_op = 0;
        if (recv(socket_placa, &cod_op, sizeof(cod_op), MSG_WAITALL) != (ssize_t)sizeof(cod_op) ||
            cod_op != PLACA_RESPUESTA_LEER) {
            log_error(planificador_logger, "Respuesta inválida de Placa al leer memoria del Job %u", jid);
            ok = false;
            break;
        }

        t_buffer* respuesta = recibir_buffer(socket_placa);
        void* bytes = NULL;
        uint32_t tamanio_leido = 0;
        if (respuesta == NULL ||
            !deserializar_placa_respuesta_leer(respuesta->stream,
                                               respuesta != NULL ? (uint32_t)respuesta->size : 0,
                                               &bytes, &tamanio_leido) ||
            tamanio_leido != rangos[i].tamanio || bytes == NULL) {
            log_error(planificador_logger, "Placa devolvió datos incompletos del Job %u", jid);
            ok = false;
        } else {
            memcpy((char*)datos + offset, bytes, tamanio_leido);
        }
        free(bytes);
        eliminar_buffer(respuesta);
        offset += rangos[i].tamanio;
    }
    pthread_mutex_unlock(&mutex_socket_placa);
    return ok;
}

static bool ejecutar_load_batch(uint32_t jid,
                               const char* nombre,
                               const t_rango_direccion_fisica* rangos,
                               uint32_t cant_rangos,
                               uint32_t tamanio) {
    if (planificador_config == NULL ||
        !config_has_property(planificador_config, "PATH_DATOS")) {
        log_error(planificador_logger, "Falta PATH_DATOS para atender LOAD_BATCH");
        return false;
    }

    if (nombre == NULL || nombre[0] == '\0' || strstr(nombre, "..") != NULL ||
        strchr(nombre, '/') != NULL || strchr(nombre, '\\') != NULL) {
        log_error(planificador_logger, "Nombre de archivo inválido para LOAD_BATCH: %s",
                  nombre != NULL ? nombre : "(null)");
        return false;
    }

    const char* directorio = config_get_string_value(planificador_config, "PATH_DATOS");
    if (directorio == NULL || directorio[0] == '\0') {
        log_error(planificador_logger, "PATH_DATOS vacío para atender LOAD_BATCH");
        return false;
    }
    char path[PATH_MAX];
    int path_len = snprintf(path, sizeof(path), "%s%s%s", directorio,
                            directorio[strlen(directorio) - 1] == '/' ? "" : "/", nombre);
    if (path_len < 0 || (size_t)path_len >= sizeof(path)) {
        log_error(planificador_logger, "Ruta de datos demasiado larga para LOAD_BATCH");
        return false;
    }

    FILE* archivo = fopen(path, "rb");
    if (archivo == NULL) {
        log_error(planificador_logger, "No se pudo abrir archivo de LOAD_BATCH: %s", path);
        return false;
    }

    void* datos = malloc(tamanio > 0 ? tamanio : 1);
    if (datos == NULL) {
        fclose(archivo);
        log_error(planificador_logger, "Sin memoria para leer archivo de LOAD_BATCH: %s", path);
        return false;
    }
    size_t leidos = fread(datos, 1, tamanio, archivo);
    bool lectura_ok = leidos == tamanio && !ferror(archivo);
    fclose(archivo);

    if (!lectura_ok) {
        log_error(planificador_logger, "El archivo %s no contiene los %u bytes solicitados",
                  path, tamanio);
        free(datos);
        return false;
    }

    if (config_has_property(planificador_config, "RETARDO_LOADER")) {
        int retardo_ms = config_get_int_value(planificador_config, "RETARDO_LOADER");
        if (retardo_ms > 0) usleep((useconds_t)retardo_ms * 1000);
    }

    bool ok = escribir_datos_en_placa(jid, rangos, cant_rangos, datos, tamanio);
    free(datos);
    if (ok) {
        log_info(planificador_logger, "## JID: %u - LOAD_BATCH %s - Tamaño: %u completado",
                 jid, nombre, tamanio);
    }
    return ok;
}

static bool ejecutar_label(uint32_t jid,
                           const t_rango_direccion_fisica* rangos,
                           uint32_t cant_rangos,
                           uint32_t tamanio) {
    log_info(planificador_logger, "## (%u) - Ingrese %u caracteres:", jid, tamanio);
    char* entrada = readline("Ingrese el texto para LABEL: ");
    if (entrada == NULL) {
        log_error(planificador_logger, "No se recibió entrada para LABEL del Job %u", jid);
        return false;
    }
    size_t largo = strlen(entrada);
    if (largo < tamanio) {
        log_error(planificador_logger, "LABEL del Job %u requiere %u caracteres, se recibieron %zu",
                  jid, tamanio, largo);
        free(entrada);
        return false;
    }

    bool ok = escribir_datos_en_placa(jid, rangos, cant_rangos, entrada, tamanio);
    if (ok) log_info(planificador_logger, "## JID: %u - LABEL - Tamaño: %u completado", jid, tamanio);
    free(entrada);
    return ok;
}

static bool ejecutar_report(uint32_t jid,
                            const t_rango_direccion_fisica* rangos,
                            uint32_t cant_rangos,
                            uint32_t tamanio) {
    if (planificador_config == NULL ||
        !config_has_property(planificador_config, "PATH_REPORTES")) {
        log_error(planificador_logger, "Falta PATH_REPORTES para atender REPORT");
        return false;
    }

    void* datos = malloc(tamanio > 0 ? tamanio : 1);
    if (datos == NULL) {
        log_error(planificador_logger, "Sin memoria para REPORT del Job %u", jid);
        return false;
    }
    if (!leer_datos_de_placa(jid, rangos, cant_rangos, datos, tamanio)) {
        free(datos);
        return false;
    }

    char* hex_reporte = malloc((size_t)tamanio * 2 + 1);
    if (hex_reporte == NULL) {
        log_error(planificador_logger, "Sin memoria para formatear REPORT del Job %u", jid);
        free(datos);
        return false;
    }
    for (uint32_t i = 0; i < tamanio; i++) {
        snprintf(hex_reporte + (i * 2), 3, "%02X", ((const unsigned char*)datos)[i]);
    }
    hex_reporte[tamanio * 2] = '\0';

    const char* path = config_get_string_value(planificador_config, "PATH_REPORTES");
    FILE* archivo = fopen(path, "a");
    if (archivo == NULL) {
        log_error(planificador_logger, "No se pudo abrir archivo de reportes: %s", path);
        free(hex_reporte);
        free(datos);
        return false;
    }

    bool ok = fprintf(archivo, "JID %u: %s\n", jid, hex_reporte) >= 0;
        if (fclose(archivo) != 0) ok = false;

        if (ok) {
            log_info(planificador_logger, "## (%u) - Reporte Logger: %s", jid, hex_reporte);
        } else {
            log_error(planificador_logger, "Error al escribir reporte del Job %u", jid);
        }

        free(hex_reporte);
        free(datos);
        return ok;
}

bool planificador_notificar_creacion_job_placa(uint32_t jid, const char* path_script) {
    if (socket_placa < 0) {
        log_warning(planificador_logger, "No se notificó a Placa la creación del Job %u: Placa no conectada", jid);
        return false;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    enviar_creacion_job(socket_placa, jid, path_script);
    pthread_mutex_unlock(&mutex_socket_placa);
    return true;
}

static inline int64_t obtener_timestamp_actual_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return ((int64_t)tv.tv_sec) * 1000 + (tv.tv_usec / 1000);
}

void actualizar_estimacion_hrrn(t_pcb* pcb, double rafaga_real) {
    if (pcb == NULL) return;
    double alfa = HRRN_ALFA;
    pcb->estimacion_rafaga = (alfa * rafaga_real) + ((1.0 - alfa) * pcb->estimacion_rafaga);
}

static double calcular_ratio_hrrn(t_pcb* pcb, int64_t tiempo_actual) {
    int64_t w = tiempo_actual - pcb->tiempo_llegada_ready;
    double s = pcb->estimacion_rafaga;
    if (s <= 0.0) s = 1.0;
    return 1.0 + ((double)w / s);
}


static void* mayor_response_ratio(void* a, void* b) {
    t_pcb* pcb_a = (t_pcb*) a;
    t_pcb* pcb_b = (t_pcb*) b;

    int64_t tiempo_actual = obtener_timestamp_actual_ms();
    
    double ratio_a = calcular_ratio_hrrn(pcb_a, tiempo_actual);
    double ratio_b = calcular_ratio_hrrn(pcb_b, tiempo_actual);

    return (ratio_a >= ratio_b) ? pcb_a : pcb_b;
}

typedef struct {
    int      socket_core;
    uint32_t jid;
    int      quantum_ms;
} t_timer_quantum_args;

static void* hilo_timer_quantum(void* arg) {
    t_timer_quantum_args* args = (t_timer_quantum_args*) arg;

    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);

    usleep((useconds_t)args->quantum_ms * 1000);

    enviar_interrupcion(args->socket_core, args->jid);

    free(args);
    return NULL;
}

static bool solicitar_operacion_storage(op_code op, const char* nombre_chk, uint32_t tamanio, void** buffer_datos) {
    if (socket_storage < 0 || nombre_chk == NULL) return false;

    pthread_mutex_lock(&mutex_socket_storage);

    if (op == STORAGE_GUARDAR_CHECKPOINT) {
        const void* contenido = (buffer_datos != NULL) ? *buffer_datos : NULL;
        enviar_storage_guardar_checkpoint(socket_storage, nombre_chk, contenido, tamanio);
    } else if (op == STORAGE_CARGAR_CHECKPOINT) {
        enviar_storage_cargar_checkpoint(socket_storage, nombre_chk);
    } else if (op == STORAGE_ELIMINAR_CHECKPOINT) {
        enviar_storage_eliminar_checkpoint(socket_storage, nombre_chk);
    } else {
        pthread_mutex_unlock(&mutex_socket_storage);
        return false;
    }

    int cod_res = 0;
    if (recv(socket_storage, &cod_res, sizeof(int), MSG_WAITALL) != (ssize_t)sizeof(int)) {
        pthread_mutex_unlock(&mutex_socket_storage);
        return false;
    }

    t_buffer* buf = recibir_buffer(socket_storage);
    if (buf == NULL) {
        pthread_mutex_unlock(&mutex_socket_storage);
        return false;
    }

    bool ok = false;
    int32_t status = STORAGE_ERROR;

    if (op == STORAGE_GUARDAR_CHECKPOINT) {
        ok = deserializar_storage_respuesta_guardar(buf->stream, (uint32_t)buf->size, &status) &&
     status == OPERACION_OK;
    } else if (op == STORAGE_CARGAR_CHECKPOINT) {
        void* contenido_recibido = NULL;
        uint32_t tamanio_recibido = 0;
        if (deserializar_storage_respuesta_cargar(buf->stream, (uint32_t)buf->size,
                                                  &status, &contenido_recibido, &tamanio_recibido)) {
            if (status == STORAGE_OK && buffer_datos != NULL) {
                *buffer_datos = contenido_recibido;
                ok = true;
            } else {
                free(contenido_recibido);
            }
        }
    } else if (op == STORAGE_ELIMINAR_CHECKPOINT) {
        ok = deserializar_storage_respuesta_eliminar(buf->stream, (uint32_t)buf->size, &status) &&
             status == STORAGE_OK;
    }

    eliminar_buffer(buf);
    pthread_mutex_unlock(&mutex_socket_storage);
    return ok;
}

static void* leer_memoria_placa_por_rangos(uint32_t jid, uint32_t tamanio_total, const t_rango_direccion_fisica* rangos, uint32_t cant_rangos) {
    void* buffer_completo = calloc(1, tamanio_total > 0 ? tamanio_total : 1);
    if (buffer_completo == NULL) return NULL;

    if (socket_placa <= 0 || rangos == NULL || cant_rangos == 0) {
        return buffer_completo;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    uint32_t offset = 0;
    for (uint32_t i = 0; i < cant_rangos; i++) {
        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = PLACA_LEER_MEMORIA;
        agregar_a_paquete(paquete, &jid, sizeof(uint32_t));
        agregar_a_paquete(paquete, (void*)&(rangos[i].direccion_fisica), sizeof(uint32_t));
        agregar_a_paquete(paquete, (void*)&(rangos[i].tamanio), sizeof(uint32_t));
        enviar_paquete(paquete, socket_placa);
        eliminar_paquete(paquete);

        log_info(planificador_logger, "## (%u) - Lectura - Dirección Física: %u Tamaño: %u",
                 jid, rangos[i].direccion_fisica, rangos[i].tamanio);

        t_buffer* buf = recibir_buffer(socket_placa);
        if (buf != NULL && buf->stream != NULL && buf->size >= (int)rangos[i].tamanio) {
            memcpy((char*)buffer_completo + offset, buf->stream, rangos[i].tamanio);
            eliminar_buffer(buf);
        } else if (buf != NULL) {
            eliminar_buffer(buf);
        }
        offset += rangos[i].tamanio;
    }
    pthread_mutex_unlock(&mutex_socket_placa);

    return buffer_completo;
}

static void escribir_memoria_placa_por_rangos(uint32_t jid, const void* datos, uint32_t tamanio_total, const t_rango_direccion_fisica* rangos, uint32_t cant_rangos) {
    if (socket_placa <= 0 || datos == NULL || rangos == NULL || cant_rangos == 0) {
        return;
    }

    pthread_mutex_lock(&mutex_socket_placa);
    uint32_t offset = 0;
    for (uint32_t i = 0; i < cant_rangos; i++) {
        uint32_t bytes_a_escribir = rangos[i].tamanio;
        if (offset + bytes_a_escribir > tamanio_total) {
            bytes_a_escribir = (tamanio_total > offset) ? (tamanio_total - offset) : 0;
        }
        if (bytes_a_escribir == 0) {
            break;
        }

        t_paquete* paquete = crear_paquete();
        paquete->codigo_operacion = PLACA_ESCRIBIR_MEMORIA;
        agregar_a_paquete(paquete, &jid, sizeof(uint32_t));
        agregar_a_paquete(paquete, (void*)&(rangos[i].direccion_fisica), sizeof(uint32_t));
        agregar_a_paquete(paquete, &bytes_a_escribir, sizeof(uint32_t));
        agregar_a_paquete(paquete, (char*)datos + offset, bytes_a_escribir);
        enviar_paquete(paquete, socket_placa);
        eliminar_paquete(paquete);

        log_info(planificador_logger, "## (%u) - Escritura - Dirección Física: %u Tamaño: %u",
                 jid, rangos[i].direccion_fisica, bytes_a_escribir);

        offset += bytes_a_escribir;
    }
    pthread_mutex_unlock(&mutex_socket_placa);
}

static void deslockear_paginas_job(uint32_t jid) {
    if (socket_placa <= 0) return;

    pthread_mutex_lock(&mutex_socket_placa);
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = PLACA_DESLOCKEO_PAGINAS;
    agregar_a_paquete(paquete, &jid, sizeof(uint32_t));
    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);
    pthread_mutex_unlock(&mutex_socket_placa);

    log_info(planificador_logger, "## (%u) - Deslockeo de páginas", jid);
}

static void finalizar_job_en_placa(uint32_t jid) {
    if (socket_placa <= 0) return;

    pthread_mutex_lock(&mutex_socket_placa);
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = PLACA_FINALIZAR_JOB;
    agregar_a_paquete(paquete, &jid, sizeof(uint32_t));
    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);
    pthread_mutex_unlock(&mutex_socket_placa);
}

static void finalizar_job_por_error(t_pcb* pcb, const char* estado_origen, const char* motivo_error) {
    if (pcb == NULL) return;

    int64_t tiempo_actual = obtener_timestamp_actual_ms();
    pcb->estado = ESTADO_EXIT;
    pcb->tiempo_fin = tiempo_actual;

    pthread_mutex_lock(&mutex_cola_exit);
    queue_push(cola_exit, pcb);
    pthread_mutex_unlock(&mutex_cola_exit);

    finalizar_job_en_placa(pcb->jid);
    sem_post(&sem_multiprogramacion);

    int64_t tiempo_total = pcb->tiempo_fin - pcb->tiempo_creacion;

    log_info(planificador_logger, "## (%u) Pasa del estado %s al estado EXIT", pcb->jid, estado_origen);
    log_info(planificador_logger,
             "## (%u) finalizó su ejecución con motivo de ERROR (%s). Estadísticas: Tiempo Total: %ld ms, Espera READY: %ld ms, Espera NEW: %ld ms, Memoria Max: %u bytes, Syscalls: %u, Page Faults: %u, Transiciones EXEC: %u",
             pcb->jid,
             motivo_error != NULL ? motivo_error : "ERROR",
             (long)tiempo_total,
             (long)pcb->tiempo_espera_ready_total,
             (long)pcb->tiempo_espera_new_total,
             pcb->max_memoria_dinamica,
             pcb->cant_syscalls,
             pcb->cant_page_faults,
             pcb->transiciones_ready_exec);
}

void procesar_desalojo_job(t_pcb* pcb, t_core* core, t_motivo_desalojo motivo, void* buffer_stream) {
    int64_t tiempo_actual = obtener_timestamp_actual_ms();

    if (motivo == MOTIVO_SYSCALL) {
        pcb->cant_syscalls++;
    }

    switch (motivo) {
        case MOTIVO_EXIT: {
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            pcb->estado = ESTADO_EXIT;
            pcb->tiempo_fin = tiempo_actual;

            pthread_mutex_lock(&mutex_cola_exit);
            queue_push(cola_exit, pcb);
            pthread_mutex_unlock(&mutex_cola_exit);

            finalizar_job_en_placa(pcb->jid);

            sem_post(&sem_multiprogramacion);

            int64_t tiempo_total = pcb->tiempo_fin - pcb->tiempo_creacion;

            log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado EXIT", pcb->jid);
            log_info(planificador_logger, 
                     "## (%u) finalizó su ejecución con motivo de SUCCESS. Estadísticas: Tiempo Total: %ld ms, Espera READY: %ld ms, Espera NEW: %ld ms, Memoria Max: %u bytes, Syscalls: %u, Page Faults: %u, Transiciones EXEC: %u",
                     pcb->jid,
                     (long)tiempo_total,
                     (long)pcb->tiempo_espera_ready_total,
                     (long)pcb->tiempo_espera_new_total,
                     pcb->max_memoria_dinamica,
                     pcb->cant_syscalls,
                     pcb->cant_page_faults,
                     pcb->transiciones_ready_exec);

            planificador_liberar_core(core);
            break;
        }

        case MOTIVO_QUANTUM: {
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            log_info(planificador_logger, "## (%u) - Desalojado por fin de quantum", pcb->jid);

            pcb->estado = ESTADO_READY;
            pcb->tiempo_llegada_ready = tiempo_actual;

            pthread_mutex_lock(&mutex_cola_ready);
            queue_push(cola_ready, pcb);
            pthread_mutex_unlock(&mutex_cola_ready);

            log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado READY", pcb->jid);

            sem_post(&sem_jobs_en_ready);
            planificador_liberar_core(core);
            break;
        }

        case MOTIVO_PAGE_FAULT: {

            pcb->cant_page_faults++;

            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            pcb->estado = ESTADO_BLOCKED;

            pthread_mutex_lock(&mutex_cola_blocked);
            queue_push(cola_blocked, pcb);
            pthread_mutex_unlock(&mutex_cola_blocked);

            log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCK", pcb->jid);
            
            // Liberamos el Core inmediatamente para que pueda ejecutar otro Job en READY
            planificador_liberar_core(core);

            uint32_t nro_pagina = 0;
            if (buffer_stream != NULL) {
                memcpy(&nro_pagina, buffer_stream, sizeof(uint32_t));
            }

            bool pagina_cargada = cargar_pagina_en_placa(pcb->jid, nro_pagina);

            pthread_mutex_lock(&mutex_cola_blocked);
            list_remove_element(cola_blocked->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_blocked);

            if (!pagina_cargada) {
                log_error(planificador_logger, "## (%u) Error al cargar página %u en Placa", pcb->jid, nro_pagina);
                finalizar_job_por_error(pcb, "BLOCK", "ERROR_PAGE_FAULT");
                break;
            }

            pcb->estado = ESTADO_READY;
            pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

            pthread_mutex_lock(&mutex_cola_ready);
            queue_push(cola_ready, pcb);
            pthread_mutex_unlock(&mutex_cola_ready);

            log_info(planificador_logger, "## (%u) Pasa del estado BLOCK al estado READY", pcb->jid);

            sem_post(&sem_jobs_en_ready);
            break;
        }

        case MOTIVO_SYSCALL: {
            t_tipo_syscall tipo_syscall = SYSCALL_EXIT;
            size_t offset = 0;

            if (buffer_stream != NULL) {
                memcpy(&tipo_syscall, (char*)buffer_stream + offset, sizeof(t_tipo_syscall));
                offset += sizeof(t_tipo_syscall);
            }

            if (tipo_syscall == SYSCALL_SAVE_CHECKPOINT) {
                log_info(planificador_logger, "## (%u) - Solicitó syscall: SAVE_CHECKPOINT", pcb->jid);

                // Pasar Job de EXEC a BLOCK y liberar el Core inmediatamente
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pcb->estado = ESTADO_BLOCKED;
                pthread_mutex_lock(&mutex_cola_blocked);
                queue_push(cola_blocked, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCK", pcb->jid);
                planificador_liberar_core(core);

                // Deserializar parámetros: [len_nombre][nombre][tamanio][cant_rangos][rangos...]
                uint32_t len_nombre = 0;
                memcpy(&len_nombre, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                char* nombre_chk = malloc(len_nombre + 1);
                memcpy(nombre_chk, (char*)buffer_stream + offset, len_nombre);
                nombre_chk[len_nombre] = '\0';
                offset += len_nombre;

                uint32_t tamanio = 0;
                memcpy(&tamanio, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                uint32_t cant_rangos = 0;
                memcpy(&cant_rangos, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                t_rango_direccion_fisica* rangos = NULL;
                if (cant_rangos > 0) {
                    rangos = malloc(sizeof(t_rango_direccion_fisica) * cant_rangos);
                    memcpy(rangos, (char*)buffer_stream + offset, sizeof(t_rango_direccion_fisica) * cant_rangos);
                }
            
                void* datos_checkpoint = leer_memoria_placa_por_rangos(pcb->jid, tamanio, rangos, cant_rangos);

                // enviar contenido al Storage para persistirlo
                bool guardado_ok = solicitar_operacion_storage(STORAGE_GUARDAR_CHECKPOINT, nombre_chk, tamanio, &datos_checkpoint);

                free(datos_checkpoint);
                free(rangos);
                free(nombre_chk);

                deslockear_paginas_job(pcb->jid);

                // desbloquear y pasar el Job a READY
                pthread_mutex_lock(&mutex_cola_blocked);
                list_remove_element(cola_blocked->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                if (guardado_ok) {
                    pcb->estado = ESTADO_READY;
                    pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

                    pthread_mutex_lock(&mutex_cola_ready);
                    queue_push(cola_ready, pcb);
                    pthread_mutex_unlock(&mutex_cola_ready);

                    log_info(planificador_logger, "## (%u) Pasa del estado BLOCK al estado READY", pcb->jid);
                    sem_post(&sem_jobs_en_ready);
                } else {
                    log_error(planificador_logger, "## (%u) Error al guardar checkpoint en Storage", pcb->jid);
                    finalizar_job_por_error(pcb, "BLOCK", "ERROR_SAVE_CHECKPOINT");
                }
                break;
            }

            if (tipo_syscall == SYSCALL_LOAD_CHECKPOINT) {
                log_info(planificador_logger, "## (%u) - Solicitó syscall: LOAD_CHECKPOINT", pcb->jid);

                // Pasar Job de EXEC a BLOCK y liberar el Core inmediatamente
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pcb->estado = ESTADO_BLOCKED;
                pthread_mutex_lock(&mutex_cola_blocked);
                queue_push(cola_blocked, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCK", pcb->jid);
                planificador_liberar_core(core);

                // Deserializar parámetros: [len_nombre][nombre][tamanio][cant_rangos][rangos...]
                uint32_t len_nombre = 0;
                memcpy(&len_nombre, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                char* nombre_chk = malloc(len_nombre + 1);
                memcpy(nombre_chk, (char*)buffer_stream + offset, len_nombre);
                nombre_chk[len_nombre] = '\0';
                offset += len_nombre;

                uint32_t tamanio = 0;
                memcpy(&tamanio, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                uint32_t cant_rangos = 0;
                memcpy(&cant_rangos, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                t_rango_direccion_fisica* rangos = NULL;
                if (cant_rangos > 0) {
                    rangos = malloc(sizeof(t_rango_direccion_fisica) * cant_rangos);
                    memcpy(rangos, (char*)buffer_stream + offset, sizeof(t_rango_direccion_fisica) * cant_rangos);
                }

                // 1. Solicitar contenido del Checkpoint al Storage
                void* datos_checkpoint = NULL;
                bool carga_ok = solicitar_operacion_storage(STORAGE_CARGAR_CHECKPOINT, nombre_chk, tamanio, &datos_checkpoint);

                // 2. Si existe, escribir los bytes en la memoria del Job en la Placa
                if (carga_ok && datos_checkpoint != NULL) {
                    escribir_memoria_placa_por_rangos(pcb->jid, datos_checkpoint, tamanio, rangos, cant_rangos);
                }

                free(datos_checkpoint);
                free(rangos);
                free(nombre_chk);

                // 3. Deslockear páginas en la Placa antes de cambiar de estado
                deslockear_paginas_job(pcb->jid);

                // 4. Remover de BLOCK y pasar a READY (o manejar error en SSO-43)
                pthread_mutex_lock(&mutex_cola_blocked);
                list_remove_element(cola_blocked->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                if (carga_ok) {
                    pcb->estado = ESTADO_READY;
                    pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

                    pthread_mutex_lock(&mutex_cola_ready);
                    queue_push(cola_ready, pcb);
                    pthread_mutex_unlock(&mutex_cola_ready);

                    log_info(planificador_logger, "## (%u) Pasa del estado BLOCK al estado READY", pcb->jid);
                    sem_post(&sem_jobs_en_ready);
                } else {
                    log_error(planificador_logger, "## (%u) Error al cargar checkpoint inexistente desde Storage", pcb->jid);
                    finalizar_job_por_error(pcb, "BLOCK", "ERROR_LOAD_CHECKPOINT");
                }
                break;
            }

            if (tipo_syscall == SYSCALL_DELETE_CHECKPOINT) {
                log_info(planificador_logger, "## (%u) - Solicitó syscall: DELETE_CHECKPOINT", pcb->jid);

                // Pasar Job de EXEC a BLOCK y liberar el Core inmediatamente
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pcb->estado = ESTADO_BLOCKED;
                pthread_mutex_lock(&mutex_cola_blocked);
                queue_push(cola_blocked, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCK", pcb->jid);
                planificador_liberar_core(core);

                uint32_t len_nombre = 0;
                memcpy(&len_nombre, (char*)buffer_stream + offset, sizeof(uint32_t));
                offset += sizeof(uint32_t);

                char* nombre_chk = malloc(len_nombre + 1);
                memcpy(nombre_chk, (char*)buffer_stream + offset, len_nombre);
                nombre_chk[len_nombre] = '\0';

                bool eliminado_ok = solicitar_operacion_storage(STORAGE_ELIMINAR_CHECKPOINT, nombre_chk, 0, NULL);
                if (!eliminado_ok) {
                    log_warning(planificador_logger, "## (%u) El checkpoint '%s' no existía o no pudo eliminarse en Storage (el Job continúa)", pcb->jid, nombre_chk);
                }
                free(nombre_chk);

                pthread_mutex_lock(&mutex_cola_blocked);
                list_remove_element(cola_blocked->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                pcb->estado = ESTADO_READY;
                pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

                pthread_mutex_lock(&mutex_cola_ready);
                queue_push(cola_ready, pcb);
                pthread_mutex_unlock(&mutex_cola_ready);

                log_info(planificador_logger, "## (%u) Pasa del estado BLOCK al estado READY", pcb->jid);
                sem_post(&sem_jobs_en_ready);
                break;
            }

            if (tipo_syscall == SYSCALL_EXIT) {
                log_info(planificador_logger, "## (%u) - Solicitó syscall: EXIT", pcb->jid);

                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pcb->estado = ESTADO_EXIT;
                pcb->tiempo_fin = tiempo_actual;

                pthread_mutex_lock(&mutex_cola_exit);
                queue_push(cola_exit, pcb);
                pthread_mutex_unlock(&mutex_cola_exit);

                finalizar_job_en_placa(pcb->jid);
                sem_post(&sem_multiprogramacion);

                int64_t tiempo_total = pcb->tiempo_fin - pcb->tiempo_creacion;

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado EXIT", pcb->jid);
                log_info(planificador_logger,
                         "## (%u) finalizó su ejecución con motivo de SUCCESS. Estadísticas: Tiempo Total: %ld ms, Espera READY: %ld ms, Espera NEW: %ld ms, Memoria Max: %u bytes, Syscalls: %u, Page Faults: %u, Transiciones EXEC: %u",
                         pcb->jid,
                         (long)tiempo_total,
                         (long)pcb->tiempo_espera_ready_total,
                         (long)pcb->tiempo_espera_new_total,
                         pcb->max_memoria_dinamica,
                         pcb->cant_syscalls,
                         pcb->cant_page_faults,
                         pcb->transiciones_ready_exec);

                planificador_liberar_core(core);
                break;
            }

            planificador_liberar_core(core);
            break;
        }

        default: {
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            finalizar_job_por_error(pcb, "EXEC", "ERROR_EJECUCION");
            planificador_liberar_core(core);
            break;
        }
        
    }
}


t_pcb* seleccionar_siguiente_job_ready(void) {
    pthread_mutex_lock(&mutex_cola_ready);

    if (queue_is_empty(cola_ready)) {
        pthread_mutex_unlock(&mutex_cola_ready);
        return NULL;
    }

    // Si usa FIFO o RR,  se remueve el primero
    if (ALGORITMO_PLANIFICACION == NULL || 
        strcmp(ALGORITMO_PLANIFICACION, "FIFO") == 0 || 
        strcmp(ALGORITMO_PLANIFICACION, "RR") == 0) {
        
        t_pcb* pcb = (t_pcb*) queue_pop(cola_ready);
        pthread_mutex_unlock(&mutex_cola_ready);
        return pcb;
    }

    // Algoritmo HRRN: recorre la cola para encontrar el mayor Response Ratio
    t_pcb* elegido = (t_pcb*) list_get_maximum(cola_ready->elements, mayor_response_ratio);
    
    if (elegido != NULL) {
        list_remove_element(cola_ready->elements, elegido);

        int64_t tiempo_actual = obtener_timestamp_actual_ms();
        double ratio = calcular_ratio_hrrn(elegido, tiempo_actual);

        log_info(planificador_logger,
                "## (%u) Prioridad HRRN calculada: %.4f - Estimación próxima ráfaga: %.4f",
                 elegido->jid, ratio, elegido->estimacion_rafaga);

        pthread_mutex_unlock(&mutex_cola_ready);
        return elegido;
    }

    pthread_mutex_unlock(&mutex_cola_ready);
    return NULL;
}


t_core* core_create(int id, int socket) {
    t_core* core = malloc(sizeof(t_core));
    if (core == NULL) {
        return NULL;
    }
    core->id = id;
    core->socket = socket;
    return core;
}

void core_destroy(t_core* core) {
    if (core != NULL) {
        free(core);
    }
}

void inicializar_planificador_corto_plazo(void) {
    cores_libres = queue_create();
    pthread_mutex_init(&mutex_cores_libres, NULL);
    sem_init(&sem_cores_disponibles, 0, 0);
    corto_plazo_activo = false;
}

void destruir_planificador_corto_plazo(void) {
    pthread_mutex_lock(&mutex_cores_libres);
    if (cores_libres != NULL) {
        while (!queue_is_empty(cores_libres)) {
            t_core* core = (t_core*) queue_pop(cores_libres);
            if (core != NULL) {
                close(core->socket);
                core_destroy(core);
            }
        }
        queue_destroy(cores_libres);
        cores_libres = NULL;
    }
    pthread_mutex_unlock(&mutex_cores_libres);
    pthread_mutex_destroy(&mutex_cores_libres);
    sem_destroy(&sem_cores_disponibles);
}

void planificador_registrar_core(int socket_core) {
    pthread_mutex_lock(&mutex_core_id);
    int id = proximo_core_id++;
    pthread_mutex_unlock(&mutex_core_id);

    t_core* core = core_create(id, socket_core);
    if (core == NULL) {
        log_error(planificador_logger, "Error de memoria al crear estructura t_core");
        close(socket_core);
        return;
    }

    pthread_mutex_lock(&mutex_cores_libres);
    queue_push(cores_libres, core);
    pthread_mutex_unlock(&mutex_cores_libres);

    sem_post(&sem_cores_disponibles);
    log_debug(planificador_logger, "Core ID %d registrado y disponible para despacho", id);
}

void planificador_liberar_core(t_core* core) {
    if (core == NULL) {
        return;
    }

    pthread_mutex_lock(&mutex_cores_libres);
    queue_push(cores_libres, core);
    pthread_mutex_unlock(&mutex_cores_libres);

    sem_post(&sem_cores_disponibles);
}

int iniciar_hilo_planificador_corto_plazo(void) {
    corto_plazo_activo = true;
    if (pthread_create(&hilo_planificador_corto_plazo, NULL, ciclo_planificador_corto_plazo, NULL) != 0) {
        log_error(planificador_logger, "Error al crear el hilo del planificador de corto plazo");
        corto_plazo_activo = false;
        return -1;
    }
    return 0;
}

void detener_planificador_corto_plazo(void) {
    if (!corto_plazo_activo) {
        return;
    }
    corto_plazo_activo = false;
    pthread_cancel(hilo_planificador_corto_plazo);
    pthread_join(hilo_planificador_corto_plazo, NULL);
}

void* ciclo_planificador_corto_plazo(void* arg) {
    (void)arg;

    while (corto_plazo_activo) {
        pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);

        // a. Esperar con sem_wait(&sem_jobs_en_ready) que exista al menos un Job en READY
        if (sem_wait(&sem_jobs_en_ready) != 0) {
            if (errno == EINTR && corto_plazo_activo) {
                continue;
            }
            break;
        }
        if (!corto_plazo_activo) {
            break;
        }

        // b. Esperar que haya al menos un Core disponible
        if (sem_wait(&sem_cores_disponibles) != 0) {
            if (errno == EINTR && corto_plazo_activo) {
                sem_post(&sem_jobs_en_ready);
                continue;
            }
            break;
        }
        if (!corto_plazo_activo) {
            sem_post(&sem_cores_disponibles);
            break;
        }

        pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);

        // c. Extraer con exclusión mutua el primer PCB de cola_ready (FIFO)
        t_pcb* pcb = seleccionar_siguiente_job_ready();
        //la funcion ya implementa los mutex. 

        if (pcb == NULL) {
            sem_post(&sem_cores_disponibles);
            continue;
        }

        // Extraer un Core disponible
        pthread_mutex_lock(&mutex_cores_libres);
        t_core* core = (t_core*) queue_pop(cores_libres);
        pthread_mutex_unlock(&mutex_cores_libres);

        if (core == NULL) {
            // Reinsertar PCB en READY
            pthread_mutex_lock(&mutex_cola_ready);
            queue_push(cola_ready, pcb);
            pthread_mutex_unlock(&mutex_cola_ready);
            sem_post(&sem_jobs_en_ready);
            continue;
        }

        // d. Actualizar métricas del PCB:
        //    - Acumular tiempo de espera en READY:
        //      pcb->tiempo_espera_ready_total += tiempo_actual_ms - pcb->tiempo_llegada_ready
        //    - Incrementar contador de transiciones:
        //      pcb->transiciones_ready_exec++
        //    - Guardar tiempo de inicio de ráfaga:
        //      pcb->tiempo_inicio_ejecucion = tiempo_actual_ms
        //    - Cambiar estado:
        //      pcb->estado = ESTADO_EXEC
        int64_t tiempo_actual_ms = obtener_timestamp_actual_ms();
        pcb->tiempo_espera_ready_total += tiempo_actual_ms - pcb->tiempo_llegada_ready;
        pcb->transiciones_ready_exec++;
        pcb->tiempo_inicio_ejecucion = tiempo_actual_ms;
        pcb->estado = ESTADO_EXEC;

        // e. Insertar con exclusión mutua el PCB en cola_exec
        pthread_mutex_lock(&mutex_cola_exec);
        queue_push(cola_exec, pcb);
        pthread_mutex_unlock(&mutex_cola_exec);

        // f. Emitir log obligatorio de cambio de estado:
        log_info(planificador_logger, "## (%u) Pasa del estado READY al estado EXEC", pcb->jid);

        // Lanzar rutina de despacho y atención en un hilo dedicado para permitir paralelismo entre Cores
        t_despacho_args* args = malloc(sizeof(t_despacho_args));
        if (args == NULL) {
            log_error(planificador_logger, "Error de memoria al despachar Job %u", pcb->jid);
            // Ejecutar sincrónicamente en caso de falla de memoria
            t_despacho_args args_stack = { .pcb = pcb, .core = core };
            rutina_atencion_core(&args_stack);
            continue;
        }

        args->pcb = pcb;
        args->core = core;

        pthread_t hilo_despacho;
        if (pthread_create(&hilo_despacho, NULL, rutina_atencion_core, args) != 0) {
            log_error(planificador_logger, "Error al crear hilo de atención de Core para Job %u", pcb->jid);
            rutina_atencion_core(args);
        } else {
            pthread_detach(hilo_despacho);
        }
    }

    return NULL;
}

void* rutina_atencion_core(void* arg) {
    t_despacho_args* args = (t_despacho_args*) arg;
    t_pcb*  pcb  = args->pcb;
    t_core* core = args->core;
    free(args);

    // 3. Despacho y Comunicación con Core:
    // Extraer el contexto de ejecución de 60 bytes del PCB y enviarlo
    t_contexto_ejecucion* ctx = pcb_extraer_contexto(pcb);
    if (ctx == NULL) {
        log_error(planificador_logger, "Error al extraer contexto del Job %u", pcb->jid);
        return NULL;
    }

    enviar_despacho_job(core->socket, ctx);
    contexto_destroy(ctx);

    
    pthread_t hilo_timer;
    bool timer_activo = false;
    if (ALGORITMO_PLANIFICACION != NULL && strcmp(ALGORITMO_PLANIFICACION, "RR") == 0) {
        t_timer_quantum_args* targs = malloc(sizeof(t_timer_quantum_args));
        if (targs != NULL) {
            targs->socket_core = core->socket;
            targs->jid = pcb->jid;
            targs->quantum_ms = RR_QUANTUM;
            if (pthread_create(&hilo_timer, NULL, hilo_timer_quantum, targs) == 0) {
                timer_activo = true;
            } else {
                log_error(planificador_logger, "Error al crear hilo de quantum para Job %u", pcb->jid);
                free(targs);
            }
        }
    }


    // Esperar la respuesta con DESALOJO_JOB
    while (1) {
        int cod_op;
        if (recv(core->socket, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            log_warning(planificador_logger, "Core desconectado durante la ejecución del Job %u", pcb->jid);

            /*if (timer_activo) {
                pthread_cancel(hilo_timer);
                pthread_join(hilo_timer, NULL);
                timer_activo = false;
            }*/

            // Devolver Job a READY ante desconexión inesperada del Core
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            // El Core se cayó a mitad de un ciclo: sus páginas siguen lockeadas en la Placa.
            // Se deslockean antes de pasarlo a READY, así no pisa el lockeo del próximo Core que lo tome.
            deslockear_paginas_en_placa(pcb->jid);

            pcb->estado = ESTADO_READY;
            pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

            pthread_mutex_lock(&mutex_cola_ready);
            queue_push(cola_ready, pcb);
            pthread_mutex_unlock(&mutex_cola_ready);

            log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado READY", pcb->jid);
            sem_post(&sem_jobs_en_ready);

            close(core->socket);
            core_destroy(core);
            return NULL;
        }
        if (cod_op == MENSAJE) {
            t_buffer* buf = recibir_buffer(core->socket);
            if (buf != NULL) {
                eliminar_buffer(buf);
            }
            continue;
        }

        if (cod_op == SYSCALL_NO_BLOQUEANTE) {
            if (!procesar_syscall_no_bloqueante(pcb, core)) {
                log_warning(planificador_logger,
                            "El Job %u continúa tras una solicitud no bloqueante inválida", pcb->jid);
            }
            continue;
        }

        if (cod_op == SYSCALL_BLOQUEANTE) {
            if (timer_activo) {
                pthread_cancel(hilo_timer);
                pthread_join(hilo_timer, NULL);
                timer_activo = false;
            }

            t_buffer* buffer = recibir_buffer(core->socket);
            if (buffer == NULL || buffer->size < (int)sizeof(t_contexto_ejecucion)) {
                log_error(planificador_logger, "Solicitud de syscall bloqueante incompleta del Core %d", core->id);
                eliminar_buffer(buffer);
                devolver_job_a_ready(pcb);
                planificador_liberar_core(core);
                return NULL;
            }

            t_syscall_tipo tipo = 0;
            t_contexto_ejecucion contexto_syscall;
            char* nombre = NULL;
            uint32_t tamanio = 0;
            t_rango_direccion_fisica* rangos = NULL;
            uint32_t cant_rangos = 0;

            bool request_ok = deserializar_syscall_bloqueante(
                buffer->stream, (uint32_t)buffer->size,
                &tipo, &contexto_syscall, &nombre, &tamanio, &rangos, &cant_rangos
            );
            eliminar_buffer(buffer);

            bool es_checkpoint = (tipo == SYSCALL_TIPO_SAVE_CHECKPOINT ||
                                  tipo == SYSCALL_TIPO_LOAD_CHECKPOINT ||
                                  tipo == SYSCALL_TIPO_DELETE_CHECKPOINT);
            bool es_io_servicio = (tipo == SYSCALL_TIPO_LOAD_BATCH ||
                                   tipo == SYSCALL_TIPO_LABEL ||
                                   tipo == SYSCALL_TIPO_REPORT);

            if (!request_ok || contexto_syscall.jid != pcb->jid || (!es_checkpoint && !es_io_servicio) ||
                ((tipo == SYSCALL_TIPO_LOAD_BATCH || es_checkpoint) && (nombre == NULL || nombre[0] == '\0'))) {
                log_error(planificador_logger, "Solicitud de syscall bloqueante inválida para Job %u", pcb->jid);
                free(nombre);
                free(rangos);
                devolver_job_a_ready(pcb);
                planificador_liberar_core(core);
                return NULL;
            }

            pcb_actualizar_contexto(pcb, &contexto_syscall);
            pcb->cant_syscalls++;
            int64_t tiempo_actual_ms = obtener_timestamp_actual_ms();
            int64_t rafaga = tiempo_actual_ms - pcb->tiempo_inicio_ejecucion;
            pcb->rafaga_anterior = rafaga;
            actualizar_estimacion_hrrn(pcb, (double)rafaga);

            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            pthread_mutex_lock(&mutex_cola_blocked);
            pcb->estado = ESTADO_BLOCKED;
            queue_push(cola_blocked, pcb);
            pthread_mutex_unlock(&mutex_cola_blocked);

            log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCKED", pcb->jid);

            if (es_checkpoint) {
                const char* nombre_chk_syscall = tipo == SYSCALL_TIPO_SAVE_CHECKPOINT ? "SAVE_CHECKPOINT"
                    : (tipo == SYSCALL_TIPO_LOAD_CHECKPOINT ? "LOAD_CHECKPOINT" : "DELETE_CHECKPOINT");
                log_info(planificador_logger, "## (%u) - Solicitó syscall: %s", pcb->jid, nombre_chk_syscall);

                // Liberar el Core inmediatamente mientras se resuelve I/O con Placa/Storage
                planificador_liberar_core(core);

                bool operacion_ok = true;
                if (tipo == SYSCALL_TIPO_SAVE_CHECKPOINT) {
                    void* datos_chk = malloc(tamanio > 0 ? tamanio : 1);
                    if (datos_chk == NULL || !leer_datos_de_placa(pcb->jid, rangos, cant_rangos, datos_chk, tamanio)) {
                        operacion_ok = false;
                    } else {
                        operacion_ok = solicitar_operacion_storage(STORAGE_GUARDAR_CHECKPOINT, nombre, tamanio, &datos_chk);
                    }
                    free(datos_chk);
                    deslockear_paginas_en_placa(pcb->jid);
                } else if (tipo == SYSCALL_TIPO_LOAD_CHECKPOINT) {
                    void* datos_chk = NULL;
                    operacion_ok = solicitar_operacion_storage(STORAGE_CARGAR_CHECKPOINT, nombre, tamanio, &datos_chk);
                    if (operacion_ok) {
                        operacion_ok = escribir_datos_en_placa(pcb->jid, rangos, cant_rangos, datos_chk, tamanio);
                    }
                    free(datos_chk);
                    deslockear_paginas_en_placa(pcb->jid);
                } else {
                    if (!solicitar_operacion_storage(STORAGE_ELIMINAR_CHECKPOINT, nombre, 0, NULL)) {
                        log_warning(planificador_logger, "## (%u) El checkpoint '%s' no existía o no pudo eliminarse en Storage (el Job continúa)", pcb->jid, nombre);
                    }
                    operacion_ok = true;
                }

                pthread_mutex_lock(&mutex_cola_blocked);
                list_remove_element(cola_blocked->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);

                if (!operacion_ok) {
                    log_error(planificador_logger, "Falló syscall %s del Job %u", nombre_chk_syscall, pcb->jid);
                    finalizar_job_por_error(pcb, "BLOCK", nombre_chk_syscall);
                } else {
                    pcb->estado = ESTADO_READY;
                    pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();
                    pthread_mutex_lock(&mutex_cola_ready);
                    queue_push(cola_ready, pcb);
                    pthread_mutex_unlock(&mutex_cola_ready);
                    log_info(planificador_logger, "## (%u) Pasa del estado BLOCKED al estado READY", pcb->jid);
                    sem_post(&sem_jobs_en_ready);
                }

                free(nombre);
                free(rangos);
                return NULL;
            }

            // Syscalls de dispositivos de servicio: LOAD_BATCH, LABEL, REPORT
            const char* nombre_syscall = tipo == SYSCALL_TIPO_LOAD_BATCH ? "LOAD_BATCH"
                : (tipo == SYSCALL_TIPO_LABEL ? "LABEL" : "REPORT");
            log_info(planificador_logger, "## (%u) - Solicitó syscall: %s", pcb->jid, nombre_syscall);
            t_cola_servicio* servicio = tipo == SYSCALL_TIPO_LOAD_BATCH ? &servicio_loader
                : (tipo == SYSCALL_TIPO_LABEL ? &servicio_labeler : &servicio_logger);
            const char* nombre_servicio = tipo == SYSCALL_TIPO_LOAD_BATCH ? "Loader"
                : (tipo == SYSCALL_TIPO_LABEL ? "Labeler" : "Logger");
            uint64_t ticket_servicio = reservar_turno_servicio(servicio);
            planificador_liberar_core(core);

            esperar_turno_servicio(servicio, ticket_servicio);
            log_info(planificador_logger, "## (%u) inicia %s", pcb->jid, nombre_servicio);
            bool operacion_ok = tipo == SYSCALL_TIPO_LOAD_BATCH
                ? ejecutar_load_batch(pcb->jid, nombre, rangos, cant_rangos, tamanio)
                : (tipo == SYSCALL_TIPO_LABEL
                    ? ejecutar_label(pcb->jid, rangos, cant_rangos, tamanio)
                    : ejecutar_report(pcb->jid, rangos, cant_rangos, tamanio));

            finalizar_turno_servicio(servicio);
            deslockear_paginas_en_placa(pcb->jid);

            pthread_mutex_lock(&mutex_cola_blocked);
            list_remove_element(cola_blocked->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_blocked);

            if (!operacion_ok) {
                log_error(planificador_logger, "Falló syscall %s del Job %u", nombre_syscall, pcb->jid);
                finalizar_job_por_error(pcb, "BLOCK", nombre_syscall);
            } else {
                log_info(planificador_logger, "## (%u) finalizó %s y pasa a READY",
                         pcb->jid, nombre_servicio);
                pcb->estado = ESTADO_READY;
                pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();
                pthread_mutex_lock(&mutex_cola_ready);
                queue_push(cola_ready, pcb);
                pthread_mutex_unlock(&mutex_cola_ready);
                log_info(planificador_logger, "## (%u) Pasa del estado BLOCKED al estado READY", pcb->jid);
                sem_post(&sem_jobs_en_ready);
            }
            free(nombre);
            free(rangos);
            return NULL;
        }

        if (cod_op == DESALOJO_JOB) {
            // El Job se desalojó: cancelar el timer de quantum si seguía activo
            if (timer_activo) {
                pthread_cancel(hilo_timer);
                pthread_join(hilo_timer, NULL);
                timer_activo = false;
            }

            t_buffer* buffer = recibir_buffer(core->socket);
            if (buffer == NULL) {
                log_error(planificador_logger, "Error al recibir buffer de DESALOJO_JOB del Job %u", pcb->jid);
                break;
            }

            t_motivo_desalojo motivo = MOTIVO_EXIT;
            t_contexto_ejecucion* ctx_actualizado = deserializar_desalojo(buffer->stream, &motivo);
            
            size_t header_desalojo_size = sizeof(t_contexto_ejecucion) + sizeof(uint32_t);
            void* payload_extra = NULL;
            if ((size_t)buffer->size > header_desalojo_size) {
                size_t extra_size = (size_t)buffer->size - header_desalojo_size;
                payload_extra = malloc(extra_size);
                if (payload_extra != NULL) {
                    memcpy(payload_extra, (char*)buffer->stream + header_desalojo_size, extra_size);
                }
            }
            eliminar_buffer(buffer);

            if (ctx_actualizado != NULL) {
                pcb_actualizar_contexto(pcb, ctx_actualizado);
                contexto_destroy(ctx_actualizado);

            } else {
                log_error(planificador_logger, "No se pudo actualizar el contexto del Job %u", pcb->jid);
                free(payload_extra);
                break;
            }

            int64_t tiempo_actual_ms = obtener_timestamp_actual_ms();
            int64_t rafaga = tiempo_actual_ms - pcb->tiempo_inicio_ejecucion;
            pcb->rafaga_anterior = rafaga;
            actualizar_estimacion_hrrn(pcb, (double)rafaga);
            
            procesar_desalojo_job(pcb, core, motivo, payload_extra);
            free(payload_extra);
            break;
        } else {
            log_warning(planificador_logger, "Operación inesperada del Core %d: %d", core->id, cod_op);
        }
    }

    return NULL;
}
