#include "planificador_corto_plazo.h"
#include "colas_estados.h"
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/time.h>
#include <unistd.h>

int RR_QUANTUM = 1500;

pthread_t       hilo_planificador_corto_plazo;
t_queue*        cores_libres = NULL;
pthread_mutex_t mutex_cores_libres;
sem_t           sem_cores_disponibles;

static volatile bool corto_plazo_activo = false;
static int           proximo_core_id = 1;
static pthread_mutex_t mutex_core_id = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t mutex_socket_placa = PTHREAD_MUTEX_INITIALIZER;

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
    return deslockeadas;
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
        pthread_mutex_lock(&mutex_cola_ready);
        t_pcb* pcb = (t_pcb*) queue_pop(cola_ready);
        pthread_mutex_unlock(&mutex_cola_ready);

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

            if (timer_activo) {
                pthread_cancel(hilo_timer);
                pthread_join(hilo_timer, NULL);
                timer_activo = false;
            }

            // Devolver Job a READY ante desconexión inesperada del Core
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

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
            if (buffer->size < (int)(sizeof(t_contexto_ejecucion) + sizeof(uint32_t))) {
                log_error(planificador_logger, "Buffer de desalojo incompleto para Job %u", pcb->jid);
                eliminar_buffer(buffer);
                break;
            }
            t_motivo_desalojo motivo = MOTIVO_EXIT;
            t_contexto_ejecucion* ctx_actualizado = deserializar_desalojo(buffer->stream, &motivo);
            uint32_t parametro = 0;
            bool parametro_valido = motivo != MOTIVO_PAGE_FAULT ||
                deserializar_desalojo_parametro(buffer->stream, (uint32_t)buffer->size, &parametro);
            eliminar_buffer(buffer);

            if (ctx_actualizado != NULL) {
                pcb_actualizar_contexto(pcb, ctx_actualizado);
                contexto_destroy(ctx_actualizado);
            } else {
                log_error(planificador_logger, "No se pudo actualizar el contexto del Job %u", pcb->jid);
                break;
            }

            if (!parametro_valido) {
                log_error(planificador_logger, "Page Fault de Job %u sin número de página válido", pcb->jid);
                break;
            }

            int64_t tiempo_actual_ms = obtener_timestamp_actual_ms();
            int64_t rafaga = tiempo_actual_ms - pcb->tiempo_inicio_ejecucion;
            pcb->rafaga_anterior = rafaga;

            // 4. Procesamiento de Fin de Job (Motivo EXIT):
            if (motivo == MOTIVO_EXIT) {
                // a. Remover el PCB de cola_exec e insertarlo en cola_exit con exclusión mutua
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pthread_mutex_lock(&mutex_cola_exit);
                queue_push(cola_exit, pcb);
                pthread_mutex_unlock(&mutex_cola_exit);

                // b. Cambiar estado: pcb->estado = ESTADO_EXIT
                pcb->estado = ESTADO_EXIT;

                // c. Liberar el cupo de multiprogramación
                sem_post(&sem_multiprogramacion);

                // d. Registrar tiempo de fin
                pcb->tiempo_fin = tiempo_actual_ms;

                // e. Calcular tiempo total de ejecución
                int64_t tiempo_total = pcb->tiempo_fin - pcb->tiempo_creacion;

                // f. Emitir log obligatorio de cambio de estado
                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado EXIT", pcb->jid);

                // g. Emitir log obligatorio de fin de Job con estadísticas
                log_info(planificador_logger,
                         "## (%u) finalizó su ejecución con motivo de SUCCESS. Estadísticas: Tiempo Total: %ld ms, Espera READY: %ld ms, Espera NEW: %ld ms, Transiciones EXEC: %u",
                         pcb->jid,
                         (long) tiempo_total,
                         (long) pcb->tiempo_espera_ready_total,
                         (long) pcb->tiempo_espera_new_total,
                         pcb->transiciones_ready_exec);

                // h. Liberar el Core asignado
                planificador_liberar_core(core);
		            } else if (motivo == MOTIVO_QUANTUM) {
                // Desalojo por fin de quantum (Round Robin): el Job vuelve a READY
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                log_info(planificador_logger, "## (%u) - Desalojado por fin de quantum", pcb->jid);

                pcb->estado = ESTADO_READY;
                pcb->tiempo_llegada_ready = tiempo_actual_ms;

                pthread_mutex_lock(&mutex_cola_ready);
                queue_push(cola_ready, pcb);
                pthread_mutex_unlock(&mutex_cola_ready);

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado READY", pcb->jid);

                sem_post(&sem_jobs_en_ready);

                planificador_liberar_core(core);
            } else if (motivo == MOTIVO_PAGE_FAULT) {
                pthread_mutex_lock(&mutex_cola_exec);
                list_remove_element(cola_exec->elements, pcb);
                pthread_mutex_unlock(&mutex_cola_exec);

                pthread_mutex_lock(&mutex_cola_blocked);
                pcb->estado = ESTADO_BLOCKED;
                queue_push(cola_blocked, pcb);
                pthread_mutex_unlock(&mutex_cola_blocked);
                pcb->cant_page_faults++;

                log_info(planificador_logger, "## (%u) Pasa del estado EXEC al estado BLOCKED", pcb->jid);
                log_info(planificador_logger, "## (%u) Page Fault - Página: %u", pcb->jid, parametro);
                planificador_liberar_core(core);

                if (cargar_pagina_en_placa(pcb->jid, parametro)) {
                    pthread_mutex_lock(&mutex_cola_blocked);
                    list_remove_element(cola_blocked->elements, pcb);
                    pthread_mutex_unlock(&mutex_cola_blocked);

                    pcb->estado = ESTADO_READY;
                    pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();
                    pthread_mutex_lock(&mutex_cola_ready);
                    queue_push(cola_ready, pcb);
                    pthread_mutex_unlock(&mutex_cola_ready);

                    log_info(planificador_logger, "## (%u) Pasa del estado BLOCKED al estado READY", pcb->jid);
                    sem_post(&sem_jobs_en_ready);
                } else {
                    log_error(planificador_logger,
                              "Job %u permanece en BLOCKED porque falló la carga de página %u",
                              pcb->jid, parametro);
                }
            } else {
                log_error(planificador_logger, "Motivo de desalojo no implementado para Job %u: %d",
                          pcb->jid, motivo);
                planificador_liberar_core(core);
            }
            break;
        } else {
            log_warning(planificador_logger, "Operación inesperada del Core %d: %d", core->id, cod_op);
        }
    }

    return NULL;
}
