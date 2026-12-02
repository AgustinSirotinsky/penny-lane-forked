#include "servicios.h"
#include "colas_estados.h"
#include "main.h"
#include <unistd.h>
#include <sys/time.h>

static t_queue* cola_loader = NULL;
static t_queue* cola_labeler = NULL;
static t_queue* cola_logger = NULL;

static pthread_mutex_t mutex_loader = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t mutex_labeler = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t mutex_logger = PTHREAD_MUTEX_INITIALIZER;

static sem_t sem_loader;
static sem_t sem_labeler;
static sem_t sem_logger;

static pthread_t hilo_loader;
static pthread_t hilo_labeler;
static pthread_t hilo_logger;

static volatile bool servicios_activos = false;

static inline int64_t obtener_timestamp_actual_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return ((int64_t)tv.tv_sec) * 1000 + (tv.tv_usec / 1000);
}


static void destruir_peticion_servicio(t_peticion_servicio* pet) {
    if (pet == NULL) return;
    if (pet->nombre_archivo != NULL) free(pet->nombre_archivo);
    if (pet->direcciones_fisicas != NULL) list_destroy_and_destroy_elements(pet->direcciones_fisicas, free);
    free(pet);
}


static void solicitar_deslockeo_paginas_placa(uint32_t jid) {
    if (socket_placa <= 0) return;
    
    t_paquete* paquete = crear_paquete();
    paquete->codigo_operacion = PLACA_DESLOCKEO_PAGINAS;
    agregar_a_paquete(paquete, &jid, sizeof(uint32_t));
    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);

    log_info(planificador_logger, "## (%u) - Deslockeo de páginas", jid);
}


static void desbloquear_y_pasar_a_ready(t_pcb* pcb, const char* nombre_servicio) {
    pthread_mutex_lock(&mutex_cola_blocked);
    list_remove_element(cola_blocked->elements, pcb);
    pthread_mutex_unlock(&mutex_cola_blocked);

    int64_t tiempo_actual = obtener_timestamp_actual_ms();
    pcb->tiempo_llegada_ready = tiempo_actual;
    pcb->estado = ESTADO_READY;

    pthread_mutex_lock(&mutex_cola_ready);
    queue_push(cola_ready, pcb);
    pthread_mutex_unlock(&mutex_cola_ready);

    sem_post(&sem_jobs_en_ready);


    log_info(planificador_logger, "## (%u) finalizó %s y pasa a READY", pcb->jid, nombre_servicio);
    log_info(planificador_logger, "## (%u) Pasa del estado BLOCK al estado READY", pcb->jid);
}

// --- Hilo Consumidor: LOADER ---
static void* ciclo_servicio_loader(void* arg) {
    (void)arg;
    while (servicios_activos) {
        sem_wait(&sem_loader);
        if (!servicios_activos) break;

        pthread_mutex_lock(&mutex_loader);
        t_peticion_servicio* pet = (t_peticion_servicio*) queue_pop(cola_loader);
        pthread_mutex_unlock(&mutex_loader);

        if (pet == NULL) continue;

        log_info(planificador_logger, "## (%u) inicia LOADER", pet->pcb->jid);

        char path_completo[512];
        snprintf(path_completo, sizeof(path_completo), "%s/%s", config_get_string_value(planificador_config, "PATH_DATOS"), pet->nombre_archivo);

        FILE* f = fopen(path_completo, "rb");
        if (f != NULL) {
            void* buffer_datos = malloc(pet->tamanio);
            memset(buffer_datos, 0, pet->tamanio);
            size_t leidos = fread(buffer_datos, 1, pet->tamanio, f);
            fclose(f);


            int retardo = config_get_int_value(planificador_config, "RETARDO_LOADER");
            usleep(retardo * 1000);

            // escribe lo leido en la memoria de la Placa en las direcciones fisicas
            if (socket_placa > 0 && leidos > 0) {
                uint32_t offset_buffer = 0;
                for (int i = 0; i < list_size(pet->direcciones_fisicas); i++) {
                    t_rango_direccion_fisica* rango = list_get(pet->direcciones_fisicas, i);
                    
                    t_paquete* paquete = crear_paquete();
                    paquete->codigo_operacion = PLACA_ESCRIBIR_MEMORIA;
                    agregar_a_paquete(paquete, &(pet->pcb->jid), sizeof(uint32_t));
                    agregar_a_paquete(paquete, &(rango->direccion_fisica), sizeof(uint32_t));
                    agregar_a_paquete(paquete, &(rango->tamanio), sizeof(uint32_t));
                    agregar_a_paquete(paquete, (char*)buffer_datos + offset_buffer, rango->tamanio);
                    enviar_paquete(paquete, socket_placa);
                    eliminar_paquete(paquete);

                    log_info(planificador_logger, "## (%u) - Escritura Dirección Física: %u Tamaño: %u", 
                             pet->pcb->jid, rango->direccion_fisica, rango->tamanio);

                    offset_buffer += rango->tamanio;
                }
            }
            free(buffer_datos);
        } else {
            log_error(planificador_logger, "Loader: No se pudo abrir el archivo %s", path_completo);
        }

        solicitar_deslockeo_paginas_placa(pet->pcb->jid);
        desbloquear_y_pasar_a_ready(pet->pcb, "LOADER");
        destruir_peticion_servicio(pet);
    }
    return NULL;
}

// --- Hilo Consumidor: LABELER ---
static void* ciclo_servicio_labeler(void* arg) {
    (void)arg;
    while (servicios_activos) {
        sem_wait(&sem_labeler);
        if (!servicios_activos) break;

        pthread_mutex_lock(&mutex_labeler);
        t_peticion_servicio* pet = (t_peticion_servicio*) queue_pop(cola_labeler);
        pthread_mutex_unlock(&mutex_labeler);

        if (pet == NULL) continue;


        log_info(planificador_logger, "## (%u) inicia LABELER", pet->pcb->jid);

        log_info(planificador_logger, "## (%u) - Ingrese %u caracteres:", pet->pcb->jid, pet->tamanio);
        printf("## (%u) - Ingrese %u caracteres: ", pet->pcb->jid, pet->tamanio);
        fflush(stdout);

        char* entrada_usuario = malloc(pet->tamanio + 1);
        memset(entrada_usuario, 0, pet->tamanio + 1);
        
        if (fgets(entrada_usuario, pet->tamanio + 1, stdin) == NULL) {
            memset(entrada_usuario, 'A', pet->tamanio);
        }

        if (socket_placa > 0) {
            uint32_t offset_buffer = 0;
            for (int i = 0; i < list_size(pet->direcciones_fisicas); i++) {
                t_rango_direccion_fisica* rango = list_get(pet->direcciones_fisicas, i);
                
                t_paquete* paquete = crear_paquete();
                paquete->codigo_operacion = PLACA_ESCRIBIR_MEMORIA;
                agregar_a_paquete(paquete, &(pet->pcb->jid), sizeof(uint32_t));
                agregar_a_paquete(paquete, &(rango->direccion_fisica), sizeof(uint32_t));
                agregar_a_paquete(paquete, &(rango->tamanio), sizeof(uint32_t));
                agregar_a_paquete(paquete, entrada_usuario + offset_buffer, rango->tamanio);
                enviar_paquete(paquete, socket_placa);
                eliminar_paquete(paquete);

                log_info(planificador_logger, "## (%u) - Escritura Dirección Física: %u Tamaño: %u", 
                         pet->pcb->jid, rango->direccion_fisica, rango->tamanio);

                offset_buffer += rango->tamanio;
            }
        }
        free(entrada_usuario);

        solicitar_deslockeo_paginas_placa(pet->pcb->jid);
        desbloquear_y_pasar_a_ready(pet->pcb, "LABELER");
        destruir_peticion_servicio(pet);
    }
    return NULL;
}

// --- Hilo Consumidor: LOGGER ---
static void* ciclo_servicio_logger(void* arg) {
    (void)arg;
    while (servicios_activos) {
        sem_wait(&sem_logger);
        if (!servicios_activos) break;

        pthread_mutex_lock(&mutex_logger);
        t_peticion_servicio* pet = (t_peticion_servicio*) queue_pop(cola_logger);
        pthread_mutex_unlock(&mutex_logger);

        if (pet == NULL) continue;

        log_info(planificador_logger, "## (%u) inicia LOGGER", pet->pcb->jid);

        void* buffer_lectura = malloc(pet->tamanio);
        memset(buffer_lectura, 0, pet->tamanio);

        // leer de la memoria de la Placa en las direcciones físicas
        if (socket_placa > 0) {
            uint32_t offset_buffer = 0;
            for (int i = 0; i < list_size(pet->direcciones_fisicas); i++) {
                t_rango_direccion_fisica* rango = list_get(pet->direcciones_fisicas, i);

                t_paquete* paquete = crear_paquete();
                paquete->codigo_operacion = PLACA_LEER_MEMORIA;
                agregar_a_paquete(paquete, &(pet->pcb->jid), sizeof(uint32_t));
                agregar_a_paquete(paquete, &(rango->direccion_fisica), sizeof(uint32_t));
                agregar_a_paquete(paquete, &(rango->tamanio), sizeof(uint32_t));
                enviar_paquete(paquete, socket_placa);
                eliminar_paquete(paquete);

                log_info(planificador_logger, "## (%u) - Lectura Dirección Física: %u Tamaño: %u", 
                         pet->pcb->jid, rango->direccion_fisica, rango->tamanio);

                t_buffer* buf = recibir_buffer(socket_placa);
                if (buf != NULL && buf->stream != NULL && buf->size >= (int)rango->tamanio) {
                    memcpy((char*)buffer_lectura + offset_buffer, buf->stream, rango->tamanio);
                    eliminar_buffer(buf);
                }
                offset_buffer += rango->tamanio;
            }
        }

        // convierte buffer en ASCII Hexadecimal
        char* hex_string = malloc((pet->tamanio * 2) + 1);
        for (uint32_t k = 0; k < pet->tamanio; k++) {
            sprintf(hex_string + (k * 2), "%02X", ((unsigned char*)buffer_lectura)[k]);
        }
        hex_string[pet->tamanio * 2] = '\0';

        // escribe en el archivo PATH_REPORTES 
        const char* path_reportes = config_get_string_value(planificador_config, "PATH_REPORTES");
        FILE* f_rep = fopen(path_reportes, "a");
        if (f_rep != NULL) {
            fprintf(f_rep, "## (%u) - %s\n", pet->pcb->jid, hex_string);
            fclose(f_rep);
        } else {
            log_error(planificador_logger, "Logger: No se pudo abrir el archivo de reportes %s", path_reportes);
        }

        free(hex_string);
        free(buffer_lectura);

        solicitar_deslockeo_paginas_placa(pet->pcb->jid);
        desbloquear_y_pasar_a_ready(pet->pcb, "LOGGER");
        destruir_peticion_servicio(pet);
    }
    return NULL;
}


void inicializar_servicios(void) {
    cola_loader = queue_create();
    cola_labeler = queue_create();
    cola_logger = queue_create();

    sem_init(&sem_loader, 0, 0);
    sem_init(&sem_labeler, 0, 0);
    sem_init(&sem_logger, 0, 0);

    servicios_activos = true;

    pthread_create(&hilo_loader, NULL, ciclo_servicio_loader, NULL);
    pthread_create(&hilo_labeler, NULL, ciclo_servicio_labeler, NULL);
    pthread_create(&hilo_logger, NULL, ciclo_servicio_logger, NULL);
}

void destruir_servicios(void) {
    servicios_activos = false;

    sem_post(&sem_loader);
    sem_post(&sem_labeler);
    sem_post(&sem_logger);

    pthread_cancel(hilo_loader);
    pthread_cancel(hilo_labeler);
    pthread_cancel(hilo_logger);

    pthread_join(hilo_loader, NULL);
    pthread_join(hilo_labeler, NULL);
    pthread_join(hilo_logger, NULL);

    if (cola_loader) queue_destroy_and_destroy_elements(cola_loader, (void*)destruir_peticion_servicio);
    if (cola_labeler) queue_destroy_and_destroy_elements(cola_labeler, (void*)destruir_peticion_servicio);
    if (cola_logger) queue_destroy_and_destroy_elements(cola_logger, (void*)destruir_peticion_servicio);

    sem_destroy(&sem_loader);
    sem_destroy(&sem_labeler);
    sem_destroy(&sem_logger);
}

void encolar_peticion_loader(t_pcb* pcb, const char* nombre_archivo, uint32_t tamanio, t_list* dirs_fisicas) {
    t_peticion_servicio* pet = malloc(sizeof(t_peticion_servicio));
    pet->pcb = pcb;
    pet->nombre_archivo = strdup(nombre_archivo);
    pet->tamanio = tamanio;
    pet->direcciones_fisicas = dirs_fisicas;

    pthread_mutex_lock(&mutex_loader);
    queue_push(cola_loader, pet);
    pthread_mutex_unlock(&mutex_loader);

    sem_post(&sem_loader);
}

void encolar_peticion_labeler(t_pcb* pcb, uint32_t tamanio, t_list* dirs_fisicas) {
    t_peticion_servicio* pet = malloc(sizeof(t_peticion_servicio));
    pet->pcb = pcb;
    pet->nombre_archivo = NULL;
    pet->tamanio = tamanio;
    pet->direcciones_fisicas = dirs_fisicas;

    pthread_mutex_lock(&mutex_labeler);
    queue_push(cola_labeler, pet);
    pthread_mutex_unlock(&mutex_labeler);

    sem_post(&sem_labeler);
}

void encolar_peticion_logger(t_pcb* pcb, uint32_t tamanio, t_list* dirs_fisicas) {
    t_peticion_servicio* pet = malloc(sizeof(t_peticion_servicio));
    pet->pcb = pcb;
    pet->nombre_archivo = NULL;
    pet->tamanio = tamanio;
    pet->direcciones_fisicas = dirs_fisicas;

    pthread_mutex_lock(&mutex_logger);
    queue_push(cola_logger, pet);
    pthread_mutex_unlock(&mutex_logger);

    sem_post(&sem_logger);
}