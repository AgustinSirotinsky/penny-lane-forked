#include "planificador_corto_plazo.h"
#include "colas_estados.h"
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/time.h>
#include <unistd.h>

pthread_t       hilo_planificador_corto_plazo;
t_queue*        cores_libres = NULL;
pthread_mutex_t mutex_cores_libres;
sem_t           sem_cores_disponibles;

static volatile bool corto_plazo_activo = false;
static int           proximo_core_id = 1;
static pthread_mutex_t mutex_core_id = PTHREAD_MUTEX_INITIALIZER;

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
    if (socket_storage <= 0) return false;

    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = op;
    uint32_t len_nombre = strlen(nombre_chk) + 1;
    
    agregar_a_paquete(paquete, &len_nombre, sizeof(uint32_t));
    agregar_a_paquete(paquete, (void*)nombre_chk, len_nombre);
    agregar_a_paquete(paquete, &tamanio, sizeof(uint32_t));

    if (op == STORAGE_GUARDAR_CHECKPOINT && buffer_datos != NULL && *buffer_datos != NULL) {
        agregar_a_paquete(paquete, *buffer_datos, tamanio);
    }

    enviar_paquete(paquete, socket_storage);
    eliminar_paquete(paquete);

    int cod_res = 0;
    if (recv(socket_storage, &cod_res, sizeof(int), MSG_WAITALL) <= 0) {
        return false;
    }

    if (cod_res == ERROR) return false;

    if (op == STORAGE_CARGAR_CHECKPOINT && buffer_datos != NULL) {
        t_buffer* buf = recibir_buffer(socket_storage);
        if (buf != NULL && buf->stream != NULL) {
            *buffer_datos = malloc(buf->size);
            memcpy(*buffer_datos, buf->stream, buf->size);
            eliminar_buffer(buf);
        }
    }

    return true;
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

            if (socket_placa > 0) {
                t_paquete* paquete = crear_paquete();
                paquete->codigo_operacion = PLACA_FINALIZAR_JOB;
                agregar_a_paquete(paquete, &(pcb->jid), sizeof(uint32_t));
                enviar_paquete(paquete, socket_placa);
                eliminar_paquete(paquete);
            }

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

            uint32_t nro_pagina = 0;
            if (buffer_stream != NULL) {
                memcpy(&nro_pagina, buffer_stream, sizeof(uint32_t));
            }


            if (socket_placa > 0) {
                t_paquete* paquete = crear_paquete();
                paquete->codigo_operacion = PLACA_CARGA_PAGINA;
                agregar_a_paquete(paquete, &(pcb->jid), sizeof(uint32_t));
                agregar_a_paquete(paquete, &nro_pagina, sizeof(uint32_t));
                enviar_paquete(paquete, socket_placa);
                eliminar_paquete(paquete);

                int respuesta_placa = 0;
                recv(socket_placa, &respuesta_placa, sizeof(int), MSG_WAITALL);
            }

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
            planificador_liberar_core(core);
            break;
        }

        case MOTIVO_SYSCALL: {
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

            // Devolver Job a READY ante desconexión inesperada del Core
            pthread_mutex_lock(&mutex_cola_exec);
            list_remove_element(cola_exec->elements, pcb);
            pthread_mutex_unlock(&mutex_cola_exec);

            pcb->estado = ESTADO_READY;
            pcb->tiempo_llegada_ready = obtener_timestamp_actual_ms();

            pthread_mutex_lock(&mutex_cola_ready);
            queue_push(cola_ready, pcb);
            pthread_mutex_unlock(&mutex_cola_ready);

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
            t_motivo_desalojo motivo = MOTIVO_EXIT;
            t_contexto_ejecucion* ctx_actualizado = deserializar_desalojo(buffer->stream, &motivo);
            eliminar_buffer(buffer);

            if (ctx_actualizado != NULL) {
                pcb_actualizar_contexto(pcb, ctx_actualizado);
                contexto_destroy(ctx_actualizado);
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
            } else {
                log_debug(planificador_logger, "Job %u desalojado con motivo %d", pcb->jid, motivo);
                planificador_liberar_core(core);
            }
            break;
        } else {
            log_warning(planificador_logger, "Operación inesperada del Core %d: %d", core->id, cod_op);
        }
    }

    return NULL;
}
