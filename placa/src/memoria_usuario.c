#include "memoria_usuario.h"
#include "main.h"

// Instancia global protegida del estado de la memoria de datos
static t_memoria_usuario memoria_usuario = {
    .espacio_usuario = NULL,
    .tam_memoria = 0,
    .tam_pagina = 0,
    .cant_marcos = 0,
    .marcos = NULL,
    .tablas_paginas_por_jid = NULL,
    .asignaciones_por_jid = NULL,
    .algoritmo_reemplazo = NULL,
    .puntero_clock = 0,
    .retardo_memoria = 0,
    .inicializada = false
};

static inline int64_t obtener_timestamp_actual_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return ((int64_t)tv.tv_sec) * 1000 + (tv.tv_usec / 1000);
}

static void destruir_lista_paginas_item(void* elemento) {
    t_list* lista = (t_list*) elemento;
    if (lista != NULL) {
        list_destroy_and_destroy_elements(lista, free);
    }
}

static void destruir_lista_asignaciones_item(void* elemento) {
    t_list* lista = (t_list*) elemento;
    if (lista != NULL) {
        list_destroy_and_destroy_elements(lista, free);
    }
}

static t_entrada_pagina* obtener_entrada_pagina_interna(uint32_t jid, uint32_t nro_pagina) {
    char key[32];
    snprintf(key, sizeof(key), "%u", jid);
    t_list* paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (paginas == NULL || nro_pagina >= (uint32_t)list_size(paginas)) {
        return NULL;
    }
    return list_get(paginas, (int)nro_pagina);
}

// --- Algoritmos de Reemplazo Internos (se ejecutan con mutex_memoria y mutex_tablas tomados) ---

static t_marco* seleccionar_victima_lru(void) {
    t_marco* victima = NULL;
    int64_t menor_ts = INT64_MAX;

    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        t_marco* m = &memoria_usuario.marcos[i];
        if (m->libre || m->locked) continue;

        if (m->timestamp_ultimo_acceso < menor_ts) {
            menor_ts = m->timestamp_ultimo_acceso;
            victima = m;
        }
    }

    return victima;
}

static t_marco* seleccionar_victima_clock_m(void) {
    uint32_t n = memoria_usuario.cant_marcos;
    if (n == 0) return NULL;

    // Ejecuta hasta 2 vueltas completas (4 pasos circulares)
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        // Paso 1 / Paso 3: Buscar (U = 0, M = 0) sin modificar bits
        for (uint32_t k = 0; k < n; k++) {
            uint32_t idx = (memoria_usuario.puntero_clock + k) % n;
            t_marco* marco = &memoria_usuario.marcos[idx];
            if (marco->libre || marco->locked) continue;

            t_entrada_pagina* entrada = obtener_entrada_pagina_interna(marco->jid_duenio, marco->nro_pagina);
            if (entrada != NULL && !entrada->uso && !entrada->modificado) {
                memoria_usuario.puntero_clock = (idx + 1) % n;
                return marco;
            }
        }

        // Paso 2 / Paso 4: Buscar (U = 0, M = 1). Modificar U = 0 en páginas no lockeadas evaluadas con U = 1.
        for (uint32_t k = 0; k < n; k++) {
            uint32_t idx = (memoria_usuario.puntero_clock + k) % n;
            t_marco* marco = &memoria_usuario.marcos[idx];
            if (marco->libre || marco->locked) continue;

            t_entrada_pagina* entrada = obtener_entrada_pagina_interna(marco->jid_duenio, marco->nro_pagina);
            if (entrada != NULL) {
                if (!entrada->uso && entrada->modificado) {
                    memoria_usuario.puntero_clock = (idx + 1) % n;
                    return marco;
                }
                if (entrada->uso) {
                    entrada->uso = false;
                }
            }
        }
    }

    return NULL;
}

bool memoria_usuario_inicializar(uint32_t tam_memoria, uint32_t tam_pagina) {
    if (tam_memoria == 0 || tam_pagina == 0 || (tam_memoria % tam_pagina != 0)) {
        return false;
    }

    if (memoria_usuario.inicializada) {
        return true;
    }

    memoria_usuario.tam_memoria = tam_memoria;
    memoria_usuario.tam_pagina = tam_pagina;
    memoria_usuario.cant_marcos = tam_memoria / tam_pagina;
    memoria_usuario.puntero_clock = 0;
    memoria_usuario.algoritmo_reemplazo = strdup("CLOCK-M");

    // 1. Asignar bloque continuo de memoria física
    memoria_usuario.espacio_usuario = malloc(tam_memoria);
    if (memoria_usuario.espacio_usuario == NULL) {
        free(memoria_usuario.algoritmo_reemplazo);
        return false;
    }
    memset(memoria_usuario.espacio_usuario, 0, tam_memoria);

    // 2. Asignar vector de marcos
    memoria_usuario.marcos = calloc(memoria_usuario.cant_marcos, sizeof(t_marco));
    if (memoria_usuario.marcos == NULL) {
        free(memoria_usuario.espacio_usuario);
        free(memoria_usuario.algoritmo_reemplazo);
        memoria_usuario.espacio_usuario = NULL;
        return false;
    }

    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        memoria_usuario.marcos[i].nro_marco = i;
        memoria_usuario.marcos[i].libre = true;
        memoria_usuario.marcos[i].locked = false;
        memoria_usuario.marcos[i].jid_duenio = 0;
        memoria_usuario.marcos[i].nro_pagina = 0;
        memoria_usuario.marcos[i].timestamp_ultimo_acceso = 0;
    }

    // 3. Crear diccionarios para tablas de páginas y asignaciones por JID
    memoria_usuario.tablas_paginas_por_jid = dictionary_create();
    if (memoria_usuario.tablas_paginas_por_jid == NULL) {
        free(memoria_usuario.marcos);
        free(memoria_usuario.espacio_usuario);
        free(memoria_usuario.algoritmo_reemplazo);
        memoria_usuario.tablas_paginas_por_jid = NULL;
        memoria_usuario.marcos = NULL;
        memoria_usuario.espacio_usuario = NULL;
        return false;
    }

    memoria_usuario.asignaciones_por_jid = dictionary_create();
    if (memoria_usuario.asignaciones_por_jid == NULL) {
        dictionary_destroy(memoria_usuario.tablas_paginas_por_jid);
        free(memoria_usuario.marcos);
        free(memoria_usuario.espacio_usuario);
        free(memoria_usuario.algoritmo_reemplazo);
        memoria_usuario.tablas_paginas_por_jid = NULL;
        memoria_usuario.marcos = NULL;
        memoria_usuario.espacio_usuario = NULL;
        return false;
    }

    pthread_mutex_init(&memoria_usuario.mutex_memoria, NULL);
    pthread_mutex_init(&memoria_usuario.mutex_tablas, NULL);
    memoria_usuario.inicializada = true;

    return true;
}

void memoria_usuario_destruir(void) {
    if (!memoria_usuario.inicializada) {
        return;
    }

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    if (memoria_usuario.tablas_paginas_por_jid != NULL) {
        dictionary_destroy_and_destroy_elements(memoria_usuario.tablas_paginas_por_jid, destruir_lista_paginas_item);
        memoria_usuario.tablas_paginas_por_jid = NULL;
    }

    if (memoria_usuario.asignaciones_por_jid != NULL) {
        dictionary_destroy_and_destroy_elements(memoria_usuario.asignaciones_por_jid, destruir_lista_asignaciones_item);
        memoria_usuario.asignaciones_por_jid = NULL;
    }

    if (memoria_usuario.marcos != NULL) {
        free(memoria_usuario.marcos);
        memoria_usuario.marcos = NULL;
    }

    if (memoria_usuario.espacio_usuario != NULL) {
        free(memoria_usuario.espacio_usuario);
        memoria_usuario.espacio_usuario = NULL;
    }

    if (memoria_usuario.algoritmo_reemplazo != NULL) {
        free(memoria_usuario.algoritmo_reemplazo);
        memoria_usuario.algoritmo_reemplazo = NULL;
    }

    memoria_usuario.puntero_clock = 0;
    memoria_usuario.inicializada = false;

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    pthread_mutex_destroy(&memoria_usuario.mutex_memoria);
    pthread_mutex_destroy(&memoria_usuario.mutex_tablas);
}

bool memoria_usuario_esta_inicializada(void) {
    return memoria_usuario.inicializada;
}

void memoria_usuario_set_algoritmo_reemplazo(const char* algo) {
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    if (memoria_usuario.algoritmo_reemplazo != NULL) {
        free(memoria_usuario.algoritmo_reemplazo);
    }
    memoria_usuario.algoritmo_reemplazo = strdup((algo != NULL) ? algo : "CLOCK-M");
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
}

const char* memoria_usuario_get_algoritmo_reemplazo(void) {
    return memoria_usuario.algoritmo_reemplazo;
}

uint32_t memoria_obtener_puntero_clock(void) {
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    uint32_t p = memoria_usuario.puntero_clock;
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    return p;
}

void memoria_set_puntero_clock(uint32_t puntero) {
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    memoria_usuario.puntero_clock = puntero % (memoria_usuario.cant_marcos > 0 ? memoria_usuario.cant_marcos : 1);
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
}

void memoria_usuario_set_retardo_memoria(uint32_t retardo_ms) {
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    memoria_usuario.retardo_memoria = retardo_ms;
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
}

uint32_t memoria_usuario_get_retardo_memoria(void) {
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    uint32_t r = memoria_usuario.retardo_memoria;
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    return r;
}

bool memoria_registrar_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return false;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    if (!dictionary_has_key(memoria_usuario.tablas_paginas_por_jid, key)) {
        t_list* lista_paginas = list_create();
        dictionary_put(memoria_usuario.tablas_paginas_por_jid, key, lista_paginas);
    }
    if (!dictionary_has_key(memoria_usuario.asignaciones_por_jid, key)) {
        t_list* lista_asig = list_create();
        dictionary_put(memoria_usuario.asignaciones_por_jid, key, lista_asig);
    }
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    return true;
}

uint32_t memoria_asignar_espacio(uint32_t jid, uint32_t tamanio) {
    if (!memoria_usuario.inicializada || tamanio == 0) {
        return UINT32_MAX;
    }

    uint32_t cant_paginas = (tamanio + memoria_usuario.tam_pagina - 1) / memoria_usuario.tam_pagina;

    if (!offload_hay_espacio(cant_paginas)) {
        return UINT32_MAX;
    }

    uint32_t* slots_reservados = malloc(cant_paginas * sizeof(uint32_t));
    if (slots_reservados == NULL) {
        return UINT32_MAX;
    }

    if (!offload_reservar_slots(cant_paginas, slots_reservados)) {
        free(slots_reservados);
        return UINT32_MAX;
    }

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);

    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas == NULL) {
        lista_paginas = list_create();
        dictionary_put(memoria_usuario.tablas_paginas_por_jid, key, lista_paginas);
    }

    t_list* lista_asig = dictionary_get(memoria_usuario.asignaciones_por_jid, key);
    if (lista_asig == NULL) {
        lista_asig = list_create();
        dictionary_put(memoria_usuario.asignaciones_por_jid, key, lista_asig);
    }

    uint32_t pagina_inicio = (uint32_t)list_size(lista_paginas);
    uint32_t dir_logica = pagina_inicio * memoria_usuario.tam_pagina;

    for (uint32_t i = 0; i < cant_paginas; i++) {
        t_entrada_pagina* entrada = malloc(sizeof(t_entrada_pagina));
        entrada->nro_pagina = pagina_inicio + i;
        entrada->presente = false;
        entrada->modificado = false;
        entrada->uso = false;
        entrada->locked = false;
        entrada->nro_marco = -1;
        entrada->slot_offload = slots_reservados[i];

        list_add(lista_paginas, entrada);
    }

    t_asignacion* asig = malloc(sizeof(t_asignacion));
    asig->dir_logica = dir_logica;
    asig->tamanio = tamanio;
    asig->cant_paginas = cant_paginas;
    asig->pagina_inicio = pagina_inicio;
    list_add(lista_asig, asig);

    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    free(slots_reservados);

    if (placa_logger != NULL) {
        log_info(placa_logger, "## JID: %u - Asignación - Dirección Lógica: %u - Tamaño: %u",
                 jid, dir_logica, tamanio);
    }

    return dir_logica;
}

bool memoria_liberar_espacio(uint32_t jid, uint32_t dir_logica) {
    if (!memoria_usuario.inicializada) {
        return false;
    }

    if (dir_logica % memoria_usuario.tam_pagina != 0) {
        return false;
    }

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_list* lista_asig = dictionary_get(memoria_usuario.asignaciones_por_jid, key);
    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);

    if (lista_asig == NULL || lista_paginas == NULL) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return false;
    }

    t_asignacion* asig_encontrada = NULL;
    int idx_asig = -1;
    int total_asigs = list_size(lista_asig);

    for (int i = 0; i < total_asigs; i++) {
        t_asignacion* a = list_get(lista_asig, i);
        if (a != NULL && a->dir_logica == dir_logica) {
            asig_encontrada = a;
            idx_asig = i;
            break;
        }
    }

    if (asig_encontrada == NULL) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return false;
    }

    uint32_t tamanio_liberado = asig_encontrada->tamanio;
    uint32_t pagina_inicio = asig_encontrada->pagina_inicio;
    uint32_t cant_paginas = asig_encontrada->cant_paginas;

    for (uint32_t i = 0; i < cant_paginas; i++) {
        uint32_t nro_pag = pagina_inicio + i;
        if (nro_pag < (uint32_t)list_size(lista_paginas)) {
            t_entrada_pagina* entrada = list_get(lista_paginas, (int)nro_pag);
            if (entrada != NULL) {
                if (entrada->presente && entrada->nro_marco >= 0 &&
                    (uint32_t)entrada->nro_marco < memoria_usuario.cant_marcos) {
                    uint32_t marco = (uint32_t)entrada->nro_marco;
                    memoria_usuario.marcos[marco].libre = true;
                    memoria_usuario.marcos[marco].locked = false;
                    memoria_usuario.marcos[marco].jid_duenio = 0;
                    memoria_usuario.marcos[marco].nro_pagina = 0;
                    memoria_usuario.marcos[marco].timestamp_ultimo_acceso = 0;
                    memset((char*)memoria_usuario.espacio_usuario + (marco * memoria_usuario.tam_pagina),
                           0, memoria_usuario.tam_pagina);
                }

                if (entrada->slot_offload != UINT32_MAX) {
                    offload_liberar_slot(entrada->slot_offload);
                    entrada->slot_offload = UINT32_MAX;
                }

                entrada->presente = false;
                entrada->nro_marco = -1;
                entrada->locked = false;
                entrada->uso = false;
                entrada->modificado = false;
            }
        }
    }

    list_remove(lista_asig, idx_asig);
    free(asig_encontrada);

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    if (placa_logger != NULL) {
        log_info(placa_logger, "## JID: %u - Liberación - Dirección Lógica: %u - Tamaño: %u",
                 jid, dir_logica, tamanio_liberado);
    }

    return true;
}

int32_t memoria_obtener_marco_mmu(uint32_t jid, uint32_t nro_pagina) {
    if (!memoria_usuario.inicializada) return -1;

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_entrada_pagina* entrada = obtener_entrada_pagina_interna(jid, nro_pagina);
    if (entrada == NULL || !entrada->presente || entrada->nro_marco < 0 ||
        (uint32_t)entrada->nro_marco >= memoria_usuario.cant_marcos) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return -1; // Page Fault
    }

    // Página presente: actualizar U, timestamp, y lockear marco y página
    entrada->uso = true;
    entrada->locked = true;

    t_marco* marco = &memoria_usuario.marcos[entrada->nro_marco];
    marco->locked = true;
    marco->timestamp_ultimo_acceso = obtener_timestamp_actual_ms();

    int32_t nro_marco = entrada->nro_marco;

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    return nro_marco;
}

bool memoria_cargar_pagina(uint32_t jid, uint32_t nro_pagina) {
    if (!memoria_usuario.inicializada) return false;

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_entrada_pagina* entrada_nueva = obtener_entrada_pagina_interna(jid, nro_pagina);
    if (entrada_nueva == NULL || entrada_nueva->slot_offload == UINT32_MAX) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return false;
    }

    // Si ya está presente, no requiere carga
    if (entrada_nueva->presente && entrada_nueva->nro_marco >= 0) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return true;
    }

    // 1. Buscar si existe algún marco físico libre
    t_marco* marco_elegido = NULL;
    bool hubo_reemplazo = false;

    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        if (memoria_usuario.marcos[i].libre) {
            marco_elegido = &memoria_usuario.marcos[i];
            break;
        }
    }

    // 2. Si no hay marcos libres, ejecutar el algoritmo de reemplazo global
    if (marco_elegido == NULL) {
        hubo_reemplazo = true;
        if (memoria_usuario.algoritmo_reemplazo != NULL &&
            strcmp(memoria_usuario.algoritmo_reemplazo, "LRU") == 0) {
            marco_elegido = seleccionar_victima_lru();
        } else {
            marco_elegido = seleccionar_victima_clock_m();
        }

        if (marco_elegido == NULL) {
            // Todos los marcos están lockeados
            pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
            pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
            return false;
        }
    }

    // 3. Tratamiento de la víctima (si hubo reemplazo)
    if (hubo_reemplazo) {
        uint32_t jid_victima = marco_elegido->jid_duenio;
        uint32_t pag_victima = marco_elegido->nro_pagina;

        if (placa_logger != NULL) {
            log_info(placa_logger, "## Reemplazo - Marco: %u - JID Víctima: %u - Página Víctima: %u",
                     marco_elegido->nro_marco, jid_victima, pag_victima);
        }

        t_entrada_pagina* entrada_victima = obtener_entrada_pagina_interna(jid_victima, pag_victima);
        if (entrada_victima != NULL) {
            if (entrada_victima->modificado) {
                void* ptr_marco = (char*)memoria_usuario.espacio_usuario +
                                  (marco_elegido->nro_marco * memoria_usuario.tam_pagina);
                offload_escribir_pagina(entrada_victima->slot_offload, ptr_marco);

                if (placa_logger != NULL) {
                    log_info(placa_logger, "## JID: %u - Bajada al Offload - Página: %u",
                             jid_victima, pag_victima);
                }
            }

            entrada_victima->presente = false;
            entrada_victima->nro_marco = -1;
            entrada_victima->modificado = false;
            entrada_victima->uso = false;
            entrada_victima->locked = false;
        }
    }

    // 4. Subida de la nueva página desde el Offload a la memoria física
    void* ptr_destino = (char*)memoria_usuario.espacio_usuario +
                        (marco_elegido->nro_marco * memoria_usuario.tam_pagina);
    offload_leer_pagina(entrada_nueva->slot_offload, ptr_destino);

    // 5. Actualizar el marco físico
    marco_elegido->libre = false;
    marco_elegido->jid_duenio = jid;
    marco_elegido->nro_pagina = nro_pagina;
    marco_elegido->timestamp_ultimo_acceso = obtener_timestamp_actual_ms();
    marco_elegido->locked = false;

    // 6. Actualizar la entrada de la nueva página
    entrada_nueva->presente = true;
    entrada_nueva->nro_marco = (int32_t)marco_elegido->nro_marco;
    entrada_nueva->modificado = false;
    entrada_nueva->uso = true;
    entrada_nueva->locked = false;

    if (placa_logger != NULL) {
        log_info(placa_logger, "## JID: %u - Subida a Memoria - Página: %u - Marco: %u",
                 jid, nro_pagina, marco_elegido->nro_marco);
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    return true;
}

t_list* memoria_obtener_asignaciones(uint32_t jid) {
    if (!memoria_usuario.inicializada) return NULL;
    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_list* lista = dictionary_get(memoria_usuario.asignaciones_por_jid, key);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return lista;
}

bool memoria_leer_fisica(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, void* buffer_destino) {
    if (!memoria_usuario.inicializada) return false;
    if (tamanio > 0 && buffer_destino == NULL) return false;

    // Validación de límites: dir_fisica + tamanio <= TAM_MEMORIA y dir_fisica < TAM_MEMORIA
    if (dir_fisica >= memoria_usuario.tam_memoria ||
        dir_fisica + tamanio > memoria_usuario.tam_memoria ||
        dir_fisica + tamanio < dir_fisica) {
        return false;
    }

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    if (memoria_usuario.retardo_memoria > 0) {
        usleep(memoria_usuario.retardo_memoria * 1000);
    }

    if (tamanio > 0) {
        memcpy(buffer_destino, (char*)memoria_usuario.espacio_usuario + dir_fisica, tamanio);

        uint32_t marco_inicio = dir_fisica / memoria_usuario.tam_pagina;
        uint32_t marco_fin = (dir_fisica + tamanio - 1) / memoria_usuario.tam_pagina;
        int64_t ts_actual = obtener_timestamp_actual_ms();

        for (uint32_t m = marco_inicio; m <= marco_fin && m < memoria_usuario.cant_marcos; m++) {
            memoria_usuario.marcos[m].timestamp_ultimo_acceso = ts_actual;
            t_entrada_pagina* entrada = NULL;
            if (!memoria_usuario.marcos[m].libre) {
                entrada = obtener_entrada_pagina_interna(memoria_usuario.marcos[m].jid_duenio,
                                                        memoria_usuario.marcos[m].nro_pagina);
            }
            if (entrada == NULL) {
                entrada = obtener_entrada_pagina_interna(jid, m);
            }
            if (entrada != NULL) {
                entrada->uso = true;
            }
        }
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    if (placa_logger != NULL && tamanio > 0) {
        log_info(placa_logger, "## JID: %u - Acción: Lectura - Dirección Física: %u - Tamaño: %u",
                 jid, dir_fisica, tamanio);
    }

    return true;
}

bool memoria_escribir_fisica(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, const void* buffer_origen) {
    if (!memoria_usuario.inicializada) return false;
    if (tamanio > 0 && buffer_origen == NULL) return false;

    // Validación de límites: dir_fisica + tamanio <= TAM_MEMORIA
    if (dir_fisica >= memoria_usuario.tam_memoria ||
        dir_fisica + tamanio > memoria_usuario.tam_memoria ||
        dir_fisica + tamanio < dir_fisica) {
        return false;
    }

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    if (memoria_usuario.retardo_memoria > 0) {
        usleep(memoria_usuario.retardo_memoria * 1000);
    }

    if (tamanio > 0) {
        memcpy((char*)memoria_usuario.espacio_usuario + dir_fisica, buffer_origen, tamanio);

        uint32_t marco_inicio = dir_fisica / memoria_usuario.tam_pagina;
        uint32_t marco_fin = (dir_fisica + tamanio - 1) / memoria_usuario.tam_pagina;
        int64_t ts_actual = obtener_timestamp_actual_ms();

        for (uint32_t m = marco_inicio; m <= marco_fin && m < memoria_usuario.cant_marcos; m++) {
            memoria_usuario.marcos[m].timestamp_ultimo_acceso = ts_actual;
            t_entrada_pagina* entrada = NULL;
            if (!memoria_usuario.marcos[m].libre) {
                entrada = obtener_entrada_pagina_interna(memoria_usuario.marcos[m].jid_duenio,
                                                        memoria_usuario.marcos[m].nro_pagina);
            }
            if (entrada == NULL) {
                entrada = obtener_entrada_pagina_interna(jid, m);
            }
            if (entrada != NULL) {
                entrada->modificado = true;
                entrada->uso = true;
            }
        }
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    if (placa_logger != NULL && tamanio > 0) {
        log_info(placa_logger, "## JID: %u - Acción: Escritura - Dirección Física: %u - Tamaño: %u",
                 jid, dir_fisica, tamanio);
    }

    return true;
}

bool memoria_deslockear_paginas_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return false;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas == NULL) {
        pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return false;
    }

    int cant = list_size(lista_paginas);
    for (int i = 0; i < cant; i++) {
        t_entrada_pagina* entrada = list_get(lista_paginas, i);
        if (entrada != NULL) {
            entrada->locked = false;
            if (entrada->presente && entrada->nro_marco >= 0 &&
                (uint32_t)entrada->nro_marco < memoria_usuario.cant_marcos) {
                memoria_usuario.marcos[entrada->nro_marco].locked = false;
            }
        }
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    return true;
}

void memoria_finalizar_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_list* lista_paginas = dictionary_remove(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas != NULL) {
        int cant = list_size(lista_paginas);
        for (int i = 0; i < cant; i++) {
            t_entrada_pagina* entrada = list_get(lista_paginas, i);
            if (entrada != NULL) {
                if (entrada->presente && entrada->nro_marco >= 0 &&
                    (uint32_t)entrada->nro_marco < memoria_usuario.cant_marcos) {
                    uint32_t marco = (uint32_t)entrada->nro_marco;
                    memoria_usuario.marcos[marco].libre = true;
                    memoria_usuario.marcos[marco].locked = false;
                    memoria_usuario.marcos[marco].jid_duenio = 0;
                    memoria_usuario.marcos[marco].nro_pagina = 0;
                    memoria_usuario.marcos[marco].timestamp_ultimo_acceso = 0;
                    memset((char*)memoria_usuario.espacio_usuario + (marco * memoria_usuario.tam_pagina),
                           0, memoria_usuario.tam_pagina);
                }
                if (entrada->slot_offload != UINT32_MAX) {
                    offload_liberar_slot(entrada->slot_offload);
                }
                free(entrada);
            }
        }
        list_destroy(lista_paginas);
    }

    t_list* lista_asig = dictionary_remove(memoria_usuario.asignaciones_por_jid, key);
    if (lista_asig != NULL) {
        list_destroy_and_destroy_elements(lista_asig, free);
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
}

t_entrada_pagina* memoria_agregar_pagina(uint32_t jid, uint32_t slot_offload) {
    if (!memoria_usuario.inicializada) return NULL;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas == NULL) {
        lista_paginas = list_create();
        if (lista_paginas == NULL) {
            pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
            return NULL;
        }
        dictionary_put(memoria_usuario.tablas_paginas_por_jid, key, lista_paginas);
    }

    t_entrada_pagina* nueva = malloc(sizeof(t_entrada_pagina));
    if (nueva == NULL) {
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return NULL;
    }

    nueva->nro_pagina = (uint32_t)list_size(lista_paginas);
    nueva->presente = false;
    nueva->modificado = false;
    nueva->uso = false;
    nueva->locked = false;
    nueva->nro_marco = -1;
    nueva->slot_offload = slot_offload;

    list_add(lista_paginas, nueva);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return nueva;
}

t_entrada_pagina* memoria_obtener_entrada_pagina(uint32_t jid, uint32_t nro_pagina) {
    if (!memoria_usuario.inicializada) return NULL;

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_entrada_pagina* entrada = obtener_entrada_pagina_interna(jid, nro_pagina);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return entrada;
}

uint32_t memoria_cantidad_paginas_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return 0;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    uint32_t cant = (lista_paginas != NULL) ? (uint32_t)list_size(lista_paginas) : 0;
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return cant;
}

uint32_t memoria_paginas_residentes_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return 0;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    uint32_t residentes = 0;
    if (lista_paginas != NULL) {
        int cant = list_size(lista_paginas);
        for (int i = 0; i < cant; i++) {
            t_entrada_pagina* entrada = list_get(lista_paginas, i);
            if (entrada != NULL && entrada->presente) {
                residentes++;
            }
        }
    }
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return residentes;
}

uint32_t memoria_marcos_libres(void) {
    if (!memoria_usuario.inicializada) return 0;
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    uint32_t libres = 0;
    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        if (memoria_usuario.marcos[i].libre) {
            libres++;
        }
    }
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    return libres;
}

uint32_t memoria_marcos_lockeados(void) {
    if (!memoria_usuario.inicializada) return 0;
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    uint32_t lockeados = 0;
    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        if (!memoria_usuario.marcos[i].libre && memoria_usuario.marcos[i].locked) {
            lockeados++;
        }
    }
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    return lockeados;
}

uint32_t memoria_marcos_ocupados(void) {
    if (!memoria_usuario.inicializada) return 0;
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);
    uint32_t ocupados = 0;
    for (uint32_t i = 0; i < memoria_usuario.cant_marcos; i++) {
        if (!memoria_usuario.marcos[i].libre) {
            ocupados++;
        }
    }
    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    return ocupados;
}

uint32_t memoria_marcos_totales(void) {
    return memoria_usuario.cant_marcos;
}

uint32_t memoria_usuario_get_tam_pagina(void) {
    return memoria_usuario.tam_pagina;
}

uint32_t memoria_cantidad_jobs(void) {
    if (!memoria_usuario.inicializada) return 0;
    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    uint32_t cant = (uint32_t)dictionary_size(memoria_usuario.tablas_paginas_por_jid);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    return cant;
}

t_list* memoria_listar_jids_activos(void) {
    if (!memoria_usuario.inicializada) return NULL;
    t_list* lista_jids = list_create();

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    void recolectar_jid(char* key, void* valor) {
        (void)valor;
        uint32_t* p_jid = malloc(sizeof(uint32_t));
        *p_jid = (uint32_t)strtoul(key, NULL, 10);
        list_add(lista_jids, p_jid);
    }
    dictionary_iterator(memoria_usuario.tablas_paginas_por_jid, recolectar_jid);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    return lista_jids;
}

void* memoria_obtener_puntero_marco(uint32_t nro_marco) {
    if (!memoria_usuario.inicializada || nro_marco >= memoria_usuario.cant_marcos) {
        return NULL;
    }
    return (char*)memoria_usuario.espacio_usuario + (nro_marco * memoria_usuario.tam_pagina);
}

t_marco* memoria_obtener_marco(uint32_t nro_marco) {
    if (!memoria_usuario.inicializada || nro_marco >= memoria_usuario.cant_marcos) {
        return NULL;
    }
    return &memoria_usuario.marcos[nro_marco];
}

t_memoria_usuario* memoria_usuario_obtener_instancia(void) {
    return &memoria_usuario;
}
