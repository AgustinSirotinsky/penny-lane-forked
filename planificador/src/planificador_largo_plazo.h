#ifndef PLANIFICADOR_LARGO_PLAZO_H_
#define PLANIFICADOR_LARGO_PLAZO_H_

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>

// Hilo del planificador de largo plazo
extern pthread_t hilo_planificador_largo_plazo;

// Inicialización y detención del planificador de largo plazo
int   iniciar_planificador_largo_plazo(double estimacion_inicial);
void  detener_planificador_largo_plazo(void);
void* ciclo_planificador_largo_plazo(void* arg);

// API para crear nuevos jobs (para Job 0 y syscall INIT_JOB)
uint32_t planificador_crear_job(const char* path_script);

// Función auxiliar para tests
void planificador_set_proximo_jid(uint32_t nuevo_jid);

#endif /* PLANIFICADOR_LARGO_PLAZO_H_ */
