#ifndef OFFLOAD_H_
#define OFFLOAD_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <commons/bitarray.h>
#include <commons/log.h>
#include <utils/utils.h>

// --- Ciclo de vida del módulo Offload ---
bool offload_inicializar(const char* path_offload, uint32_t tam_offload, uint32_t tam_pagina, uint32_t retardo_offload);
void offload_destruir(void);
bool offload_esta_inicializado(void);

// --- Gestión de slots de swap ---
int32_t offload_reservar_slot(void);
bool    offload_reservar_slots(uint32_t cant_requerida, uint32_t* slots_asignados);
void    offload_liberar_slot(uint32_t nro_slot);
bool    offload_hay_espacio(uint32_t cant_slots_requeridos);

// --- Acceso a disco (simulación monohilo con retardo) ---
bool offload_escribir_pagina(uint32_t nro_slot, const void* buffer);
bool offload_leer_pagina(uint32_t nro_slot, void* buffer);

// --- Consultas y métricas (Comando INFO) ---
uint32_t offload_slots_libres(void);
uint32_t offload_slots_ocupados(void);
uint32_t offload_slots_totales(void);
uint32_t offload_tam_total(void);

#endif /* OFFLOAD_H_ */
