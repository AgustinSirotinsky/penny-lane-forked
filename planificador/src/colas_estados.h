#ifndef COLAS_ESTADOS_H_
#define COLAS_ESTADOS_H_

#include <pthread.h>
#include <semaphore.h>
#include <commons/collections/queue.h>
#include <utils/pcb.h>

// Colas de estados para PCBs
extern t_queue* cola_new;
extern t_queue* cola_ready;
extern t_queue* cola_exec;
extern t_queue* cola_blocked;
extern t_queue* cola_exit;

// Mutexes para acceso concurrente seguro a cada cola
extern pthread_mutex_t mutex_cola_new;
extern pthread_mutex_t mutex_cola_ready;
extern pthread_mutex_t mutex_cola_exec;
extern pthread_mutex_t mutex_cola_blocked;
extern pthread_mutex_t mutex_cola_exit;

// Semáforos de sincronización
extern sem_t sem_multiprogramacion;
extern sem_t sem_jobs_en_new;
extern sem_t sem_jobs_en_ready;

// Inicialización y liberación de estructuras
void inicializar_colas_estados(int grado_multiprogramacion);
void destruir_colas_estados(void);

#endif /* COLAS_ESTADOS_H_ */
