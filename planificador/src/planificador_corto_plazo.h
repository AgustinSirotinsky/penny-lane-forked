#ifndef PLANIFICADOR_CORTO_PLAZO_H_
#define PLANIFICADOR_CORTO_PLAZO_H_

#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <semaphore.h>
#include <commons/collections/queue.h>
#include <utils/pcb.h>
#include <utils/utils.h>

// Estructura representativa de un Core conectado
typedef struct {
    int id;
    int socket;
} t_core;

// Argumentos para la rutina de atención y despacho a Core
typedef struct {
    t_pcb*  pcb;
    t_core* core;
} t_despacho_args;

// Declaraciones de sincronización y estado
extern pthread_t       hilo_planificador_corto_plazo;
extern t_queue*        cores_libres;
extern pthread_mutex_t mutex_cores_libres;
extern sem_t           sem_cores_disponibles;

// Ciclo de vida del planificador de corto plazo
void inicializar_planificador_corto_plazo(void);
int  iniciar_hilo_planificador_corto_plazo(void);
void detener_planificador_corto_plazo(void);
void destruir_planificador_corto_plazo(void);

// Ciclo principal del hilo despachador
void* ciclo_planificador_corto_plazo(void* arg);

// Gestión y pool de Cores
t_core* core_create(int id, int socket);
void    core_destroy(t_core* core);
void    planificador_registrar_core(int socket_core);
void    planificador_liberar_core(t_core* core);
bool    planificador_notificar_creacion_job_placa(uint32_t jid, const char* path_script);

// Despacho y atención de retorno del Core
void* rutina_atencion_core(void* arg);

//Para algoritmo HRRN
t_pcb*  seleccionar_siguiente_job_ready(void);
void    actualizar_estimacion_hrrn(t_pcb* pcb, double rafaga_real);

#endif /* PLANIFICADOR_CORTO_PLAZO_H_ */
