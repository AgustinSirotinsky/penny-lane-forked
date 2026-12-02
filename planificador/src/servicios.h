#ifndef SERVICIOS_H_
#define SERVICIOS_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <pthread.h>
#include <semaphore.h>
#include <commons/collections/queue.h>
#include <commons/log.h>
#include <commons/config.h>
#include <utils/pcb.h>
#include <utils/utils.h>

typedef struct {
    t_pcb* pcb;
    char* nombre_archivo;                    
    uint32_t tamanio;
    t_list* direcciones_fisicas;                  
} t_peticion_servicio;


void inicializar_servicios(void);
void destruir_servicios(void);

void encolar_peticion_loader(t_pcb* pcb, const char* nombre_archivo, uint32_t tamanio, t_list* dirs_fisicas);
void encolar_peticion_labeler(t_pcb* pcb, uint32_t tamanio, t_list* dirs_fisicas);
void encolar_peticion_logger(t_pcb* pcb, uint32_t tamanio, t_list* dirs_fisicas);

#endif 