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
    .inicializada = false
};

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

    // 1. Asignar bloque continuo de memoria física
    memoria_usuario.espacio_usuario = malloc(tam_memoria);
    if (memoria_usuario.espacio_usuario == NULL) {
        return false;
    }
    memset(memoria_usuario.espacio_usuario, 0, tam_memoria);

    // 2. Asignar vector de marcos
    memoria_usuario.marcos = calloc(memoria_usuario.cant_marcos, sizeof(t_marco));
    if (memoria_usuario.marcos == NULL) {
        free(memoria_usuario.espacio_usuario);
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
        memoria_usuario.marcos = NULL;
        memoria_usuario.espacio_usuario = NULL;
        return false;
    }

    memoria_usuario.asignaciones_por_jid = dictionary_create();
    if (memoria_usuario.asignaciones_por_jid == NULL) {
        dictionary_destroy(memoria_usuario.tablas_paginas_por_jid);
        free(memoria_usuario.marcos);
        free(memoria_usuario.espacio_usuario);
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

    memoria_usuario.inicializada = false;

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    pthread_mutex_destroy(&memoria_usuario.mutex_memoria);
    pthread_mutex_destroy(&memoria_usuario.mutex_tablas);
}

bool memoria_usuario_esta_inicializada(void) {
    return memoria_usuario.inicializada;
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

    // 1. Calcular cuántas páginas lógicas se requieren (redondeo hacia arriba)
    uint32_t cant_paginas = (tamanio + memoria_usuario.tam_pagina - 1) / memoria_usuario.tam_pagina;

    // 2. Verificar disponibilidad de slots en el Offload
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

    // 3. La asignación comienza al inicio de una página. La dirección lógica es nro_primera_pagina * TAM_PAGINA
    uint32_t pagina_inicio = (uint32_t)list_size(lista_paginas);
    uint32_t dir_logica = pagina_inicio * memoria_usuario.tam_pagina;

    // 4. Crear e insertar las t_entrada_pagina en la tabla de páginas del Job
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

    // 5. Registrar metadatos de la asignación para su posterior liberación
    t_asignacion* asig = malloc(sizeof(t_asignacion));
    asig->dir_logica = dir_logica;
    asig->tamanio = tamanio;
    asig->cant_paginas = cant_paginas;
    asig->pagina_inicio = pagina_inicio;
    list_add(lista_asig, asig);

    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
    free(slots_reservados);

    // 6. Log obligatorio de Asignación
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

    // 1. Validar alineación con el tamaño de página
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

    // 2. Buscar el bloque previamente asignado correspondiente a dir_logica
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

    // 3. Liberar marcos físicos y slots del Offload de cada página involucrada
    for (uint32_t i = 0; i < cant_paginas; i++) {
        uint32_t nro_pag = pagina_inicio + i;
        if (nro_pag < (uint32_t)list_size(lista_paginas)) {
            t_entrada_pagina* entrada = list_get(lista_paginas, (int)nro_pag);
            if (entrada != NULL) {
                // Liberar marco físico si estaba presente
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

                // Liberar slot en Offload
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

    // 4. Remover el registro de la asignación
    list_remove(lista_asig, idx_asig);
    free(asig_encontrada);

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);

    // 5. Log obligatorio de Liberación
    if (placa_logger != NULL) {
        log_info(placa_logger, "## JID: %u - Liberación - Dirección Lógica: %u - Tamaño: %u",
                 jid, dir_logica, tamanio_liberado);
    }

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

void memoria_deslockear_paginas_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas != NULL) {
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
    }

    pthread_mutex_unlock(&memoria_usuario.mutex_memoria);
    pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
}

void memoria_finalizar_job(uint32_t jid) {
    if (!memoria_usuario.inicializada) return;

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    pthread_mutex_lock(&memoria_usuario.mutex_memoria);

    // 1. Destruir y liberar páginas y marcos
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

    // 2. Destruir y liberar asignaciones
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

    char key[32];
    snprintf(key, sizeof(key), "%u", jid);

    pthread_mutex_lock(&memoria_usuario.mutex_tablas);
    t_list* lista_paginas = dictionary_get(memoria_usuario.tablas_paginas_por_jid, key);
    if (lista_paginas == NULL) {
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return NULL;
    }

    if (nro_pagina >= (uint32_t)list_size(lista_paginas)) {
        pthread_mutex_unlock(&memoria_usuario.mutex_tablas);
        return NULL;
    }

    t_entrada_pagina* entrada = list_get(lista_paginas, (int)nro_pagina);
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
