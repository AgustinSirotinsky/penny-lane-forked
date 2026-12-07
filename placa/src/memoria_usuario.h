#ifndef MEMORIA_USUARIO_H_
#define MEMORIA_USUARIO_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <pthread.h>
#include <sys/time.h>
#include <commons/collections/dictionary.h>
#include <commons/collections/list.h>
#include <commons/log.h>
#include <utils/utils.h>
#include "offload.h"

// --- Estructura para cada entrada de la Tabla de Páginas ---
typedef struct {
    uint32_t nro_pagina;
    bool presente;
    bool modificado;
    bool uso;
    bool locked;
    int32_t nro_marco;      // -1 si no se encuentra en memoria física
    uint32_t slot_offload;  // Índice de bloque/página reservado en archivo de swap (UINT32_MAX si fue liberado)
} t_entrada_pagina;

// --- Estructura para cada Marco de la Memoria Física ---
typedef struct {
    uint32_t nro_marco;
    bool libre;
    bool locked;
    uint32_t jid_duenio;
    uint32_t nro_pagina;
    int64_t timestamp_ultimo_acceso; // Para algoritmo de reemplazo LRU
} t_marco;

// --- Estructura para registrar asignaciones (ALLOC) ---
typedef struct {
    uint32_t dir_logica;
    uint32_t tamanio;
    uint32_t cant_paginas;
    uint32_t pagina_inicio;
} t_asignacion;

// --- Estructura de Administración Global de Memoria de Usuario ---
typedef struct {
    void*            espacio_usuario;         // Bloque contiguo asignado con malloc(TAM_MEMORIA)
    uint32_t         tam_memoria;
    uint32_t         tam_pagina;
    uint32_t         cant_marcos;
    t_marco*         marcos;                  // Vector de marcos de tamaño cant_marcos
    t_dictionary*    tablas_paginas_por_jid;  // Diccionario key="<JID>", value=t_list* de t_entrada_pagina*
    t_dictionary*    asignaciones_por_jid;    // Diccionario key="<JID>", value=t_list* de t_asignacion*
    pthread_mutex_t  mutex_memoria;           // Exclusión mutua para marcos y memoria física
    pthread_mutex_t  mutex_tablas;            // Exclusión mutua para tablas de páginas y asignaciones
    char*            algoritmo_reemplazo;     // "LRU" o "CLOCK-M"
    uint32_t         puntero_clock;           // Puntero circular para CLOCK-M
    uint32_t         retardo_memoria;         // Retardo en milisegundos para lecturas/escrituras físicas
    bool             inicializada;
} t_memoria_usuario;

// --- Ciclo de Vida del Módulo de Memoria ---
bool memoria_usuario_inicializar(uint32_t tam_memoria, uint32_t tam_pagina);
void memoria_usuario_destruir(void);
bool memoria_usuario_esta_inicializada(void);

// --- Configuración y Control de Memoria y Algoritmos ---
void        memoria_usuario_set_algoritmo_reemplazo(const char* algo);
const char* memoria_usuario_get_algoritmo_reemplazo(void);
uint32_t    memoria_obtener_puntero_clock(void);
void        memoria_set_puntero_clock(uint32_t puntero);
void        memoria_usuario_set_retardo_memoria(uint32_t retardo_ms);
uint32_t    memoria_usuario_get_retardo_memoria(void);
uint32_t    memoria_usuario_get_tam_pagina(void);

// --- Asignación y Liberación Dinámica de Memoria (ALLOC / FREE) ---
uint32_t memoria_asignar_espacio(uint32_t jid, uint32_t tamanio);
bool     memoria_liberar_espacio(uint32_t jid, uint32_t dir_logica);
t_list*  memoria_obtener_asignaciones(uint32_t jid);

// --- Traducción MMU y Paginación bajo Demanda (Page Fault) ---
int32_t  memoria_obtener_marco_mmu(uint32_t jid, uint32_t nro_pagina);
bool     memoria_cargar_pagina(uint32_t jid, uint32_t nro_pagina);

// --- Acceso a Memoria Física (Lectura y Escritura) ---
bool     memoria_leer_fisica(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, void* buffer_destino);
bool     memoria_escribir_fisica(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, const void* buffer_origen);

// --- Gestión de Jobs y Páginas ---
bool               memoria_registrar_job(uint32_t jid);
bool               memoria_deslockear_paginas_job(uint32_t jid);
void               memoria_finalizar_job(uint32_t jid);
t_entrada_pagina*  memoria_agregar_pagina(uint32_t jid, uint32_t slot_offload);
t_entrada_pagina*  memoria_obtener_entrada_pagina(uint32_t jid, uint32_t nro_pagina);
uint32_t           memoria_cantidad_paginas_job(uint32_t jid);
uint32_t           memoria_paginas_residentes_job(uint32_t jid);

// --- Consultas y Métricas de Estado (Comandos INFO / TLS) ---
uint32_t memoria_marcos_libres(void);
uint32_t memoria_marcos_lockeados(void);
uint32_t memoria_marcos_ocupados(void);
uint32_t memoria_marcos_totales(void);
uint32_t memoria_cantidad_jobs(void);
t_list*  memoria_listar_jids_activos(void);

// --- Acceso a Espacio Físico ---
void*    memoria_obtener_puntero_marco(uint32_t nro_marco);
t_marco* memoria_obtener_marco(uint32_t nro_marco);
t_memoria_usuario* memoria_usuario_obtener_instancia(void);

#endif /* MEMORIA_USUARIO_H_ */
