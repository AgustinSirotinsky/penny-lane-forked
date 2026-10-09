#include "planificador_largo_plazo.h"
#include "colas_estados.h"
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/time.h>

pthread_t hilo_planificador_largo_plazo;
static double estimacion_inicial_global = 10000.0;
static uint32_t proximo_jid = 1;
static pthread_mutex_t mutex_jid = PTHREAD_MUTEX_INITIALIZER;
static volatile bool largo_plazo_activo = false;

static inline int64_t obtener_timestamp_actual_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return ((int64_t)tv.tv_sec) * 1000 + (tv.tv_usec / 1000);
}

void* ciclo_planificador_largo_plazo(void* arg) {
    (void)arg;

    while (largo_plazo_activo) {
        pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);

        // a. Esperar con sem_wait(&sem_jobs_en_new)
        if (sem_wait(&sem_jobs_en_new) != 0) {
            if (errno == EINTR && largo_plazo_activo) {
                continue;
            }
            break;
        }

        if (!largo_plazo_activo) {
            break;
        }

        // b. Esperar cupo con sem_wait(&sem_multiprogramacion)
        if (sem_wait(&sem_multiprogramacion) != 0) {
            if (errno == EINTR && largo_plazo_activo) {
                sem_post(&sem_jobs_en_new);
                continue;
            }
            break;
        }

        if (!largo_plazo_activo) {
            sem_post(&sem_multiprogramacion);
            break;
        }

        // Proteger sección crítica de cancelación para evitar dejar mutexes tomados
        pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);

        // c. Tomar el primer PCB de cola_new con mutex
        pthread_mutex_lock(&mutex_cola_new);
        t_pcb* pcb = (t_pcb*) queue_pop(cola_new);
        pthread_mutex_unlock(&mutex_cola_new);

        if (pcb == NULL) {
            sem_post(&sem_multiprogramacion);
            continue;
        }

        // d. Actualizar métricas del PCB:
        //    - pcb->tiempo_espera_new_total = tiempo_actual_ms - pcb->tiempo_creacion
        //    - pcb->tiempo_llegada_ready = tiempo_actual_ms
        //    - pcb->estado = ESTADO_READY
        int64_t tiempo_actual_ms = obtener_timestamp_actual_ms();
        pcb->tiempo_espera_new_total = tiempo_actual_ms - pcb->tiempo_creacion;
        pcb->tiempo_llegada_ready = tiempo_actual_ms;
        pcb->estado = ESTADO_READY;

        // e. Insertar el PCB en cola_ready con mutex
        pthread_mutex_lock(&mutex_cola_ready);
        queue_push(cola_ready, pcb);
        pthread_mutex_unlock(&mutex_cola_ready);

        // f. Ejecutar sem_post(&sem_jobs_en_ready)
        sem_post(&sem_jobs_en_ready);

        // g. Emitir log obligatorio
        log_info(planificador_logger, "## (%u) Pasa del estado NEW al estado READY", pcb->jid);
    }

    return NULL;
}

int iniciar_planificador_largo_plazo(double estimacion_inicial) {
    estimacion_inicial_global = estimacion_inicial;
    largo_plazo_activo = true;

    if (pthread_create(&hilo_planificador_largo_plazo, NULL, ciclo_planificador_largo_plazo, NULL) != 0) {
        log_error(planificador_logger, "Error al crear el hilo del planificador de largo plazo");
        largo_plazo_activo = false;
        return -1;
    }

    return 0;
}

void detener_planificador_largo_plazo(void) {
    if (!largo_plazo_activo) {
        return;
    }

    largo_plazo_activo = false;
    pthread_cancel(hilo_planificador_largo_plazo);
    pthread_join(hilo_planificador_largo_plazo, NULL);
}

uint32_t planificador_crear_job(const char* path_script) {
    pthread_mutex_lock(&mutex_jid);
    uint32_t jid = proximo_jid++;
    pthread_mutex_unlock(&mutex_jid);

    t_pcb* pcb = pcb_create(jid, path_script, estimacion_inicial_global);
    if (pcb == NULL) {
        log_error(planificador_logger, "Error al crear PCB para el script: %s", path_script);
        return (uint32_t)-1;
    }

    pthread_mutex_lock(&mutex_cola_new);
    queue_push(cola_new, pcb);
    pthread_mutex_unlock(&mutex_cola_new);

    sem_post(&sem_jobs_en_new);

    log_info(planificador_logger, "## (%u) Se crea el Job - Estado: NEW", pcb->jid);

    if (socket_placa != -1) {
        enviar_creacion_job(socket_placa, pcb->jid, pcb->path_script);
    }

    return jid;
}

void planificador_set_proximo_jid(uint32_t nuevo_jid) {
    pthread_mutex_lock(&mutex_jid);
    proximo_jid = nuevo_jid;
    pthread_mutex_unlock(&mutex_jid);
}
