#include "colas_estados.h"
#include <stdlib.h>

// Instancias de colas de estados
t_queue* cola_new = NULL;
t_queue* cola_ready = NULL;
t_queue* cola_exec = NULL;
t_queue* cola_blocked = NULL;
t_queue* cola_exit = NULL;

// Instancias de mutexes
pthread_mutex_t mutex_cola_new;
pthread_mutex_t mutex_cola_ready;
pthread_mutex_t mutex_cola_exec;
pthread_mutex_t mutex_cola_blocked;
pthread_mutex_t mutex_cola_exit;

// Instancias de semáforos
sem_t sem_multiprogramacion;
sem_t sem_jobs_en_new;
sem_t sem_jobs_en_ready;

void inicializar_colas_estados(int grado_multiprogramacion) {
    cola_new = queue_create();
    cola_ready = queue_create();
    cola_exec = queue_create();
    cola_blocked = queue_create();
    cola_exit = queue_create();

    pthread_mutex_init(&mutex_cola_new, NULL);
    pthread_mutex_init(&mutex_cola_ready, NULL);
    pthread_mutex_init(&mutex_cola_exec, NULL);
    pthread_mutex_init(&mutex_cola_blocked, NULL);
    pthread_mutex_init(&mutex_cola_exit, NULL);

    sem_init(&sem_multiprogramacion, 0, (unsigned int)grado_multiprogramacion);
    sem_init(&sem_jobs_en_new, 0, 0);
    sem_init(&sem_jobs_en_ready, 0, 0);
}

static void destruir_pcb_elemento(void* elemento) {
    t_pcb* pcb = (t_pcb*)elemento;
    if (pcb != NULL) {
        pcb_destroy(pcb);
    }
}

void destruir_colas_estados(void) {
    if (cola_new != NULL) {
        pthread_mutex_lock(&mutex_cola_new);
        queue_destroy_and_destroy_elements(cola_new, destruir_pcb_elemento);
        cola_new = NULL;
        pthread_mutex_unlock(&mutex_cola_new);
        pthread_mutex_destroy(&mutex_cola_new);
    }

    if (cola_ready != NULL) {
        pthread_mutex_lock(&mutex_cola_ready);
        queue_destroy_and_destroy_elements(cola_ready, destruir_pcb_elemento);
        cola_ready = NULL;
        pthread_mutex_unlock(&mutex_cola_ready);
        pthread_mutex_destroy(&mutex_cola_ready);
    }

    if (cola_exec != NULL) {
        pthread_mutex_lock(&mutex_cola_exec);
        queue_destroy_and_destroy_elements(cola_exec, destruir_pcb_elemento);
        cola_exec = NULL;
        pthread_mutex_unlock(&mutex_cola_exec);
        pthread_mutex_destroy(&mutex_cola_exec);
    }

    if (cola_blocked != NULL) {
        pthread_mutex_lock(&mutex_cola_blocked);
        queue_destroy_and_destroy_elements(cola_blocked, destruir_pcb_elemento);
        cola_blocked = NULL;
        pthread_mutex_unlock(&mutex_cola_blocked);
        pthread_mutex_destroy(&mutex_cola_blocked);
    }

    if (cola_exit != NULL) {
        pthread_mutex_lock(&mutex_cola_exit);
        queue_destroy_and_destroy_elements(cola_exit, destruir_pcb_elemento);
        cola_exit = NULL;
        pthread_mutex_unlock(&mutex_cola_exit);
        pthread_mutex_destroy(&mutex_cola_exit);
    }

    sem_destroy(&sem_multiprogramacion);
    sem_destroy(&sem_jobs_en_new);
    sem_destroy(&sem_jobs_en_ready);
}
