#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <CUnit/Basic.h>
#include <commons/log.h>
#include <commons/config.h>
#include "../src/colas_estados.h"
#include "../src/planificador_largo_plazo.h"
#include "../src/main.h"

// Variables globales requeridas por el módulo
t_config* planificador_config = NULL;
t_log*    planificador_logger = NULL;
char* LOG_LEVEL = "INFO";
char* ALGORITMO_PLANIFICACION = "FIFO";
int GRADO_MULTIPROGRAMACION = 4;
double ESTIMACION_INICIAL = 10000.0;
int socket_placa = -1;
int socket_storage = -1;

static void test_inicializar_y_destruir_colas(void) {
    inicializar_colas_estados(3);

    CU_ASSERT_PTR_NOT_NULL_FATAL(cola_new);
    CU_ASSERT_PTR_NOT_NULL_FATAL(cola_ready);
    CU_ASSERT_PTR_NOT_NULL_FATAL(cola_exec);
    CU_ASSERT_PTR_NOT_NULL_FATAL(cola_blocked);
    CU_ASSERT_PTR_NOT_NULL_FATAL(cola_exit);

    CU_ASSERT_TRUE(queue_is_empty(cola_new));
    CU_ASSERT_TRUE(queue_is_empty(cola_ready));
    CU_ASSERT_TRUE(queue_is_empty(cola_exec));
    CU_ASSERT_TRUE(queue_is_empty(cola_blocked));
    CU_ASSERT_TRUE(queue_is_empty(cola_exit));

    destruir_colas_estados();
}

static void test_transicion_job0_new_a_ready(void) {
    inicializar_colas_estados(2);
    int res = iniciar_planificador_largo_plazo(10000.0);
    CU_ASSERT_EQUAL_FATAL(res, 0);

    // Crear Job 0 como especifica el punto 4
    t_pcb* pcb_0 = pcb_create(0, "scripts/job0.asm", 10000.0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_0);
    CU_ASSERT_EQUAL(pcb_0->estado, ESTADO_NEW);

    pthread_mutex_lock(&mutex_cola_new);
    queue_push(cola_new, pcb_0);
    pthread_mutex_unlock(&mutex_cola_new);

    sem_post(&sem_jobs_en_new);

    // Esperar a que el planificador de largo plazo lo mueva a READY
    sem_wait(&sem_jobs_en_ready);

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 1);
    t_pcb* pcb_ready = (t_pcb*) queue_peek(cola_ready);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_ready);
    CU_ASSERT_EQUAL(pcb_ready->jid, 0);
    CU_ASSERT_EQUAL(pcb_ready->estado, ESTADO_READY);
    CU_ASSERT_TRUE(pcb_ready->tiempo_espera_new_total >= 0);
    CU_ASSERT_TRUE(pcb_ready->tiempo_llegada_ready > 0);
    pthread_mutex_unlock(&mutex_cola_ready);

    detener_planificador_largo_plazo();
    destruir_colas_estados();
}

static void test_planificador_crear_job_incremental(void) {
    inicializar_colas_estados(5);
    planificador_set_proximo_jid(1);
    iniciar_planificador_largo_plazo(8000.0);

    uint32_t jid1 = planificador_crear_job("scripts/script_1.asm");
    uint32_t jid2 = planificador_crear_job("scripts/script_2.asm");
    uint32_t jid3 = planificador_crear_job("scripts/script_3.asm");

    CU_ASSERT_EQUAL(jid1, 1);
    CU_ASSERT_EQUAL(jid2, 2);
    CU_ASSERT_EQUAL(jid3, 3);

    // Los 3 jobs deben transicionar a READY
    sem_wait(&sem_jobs_en_ready);
    sem_wait(&sem_jobs_en_ready);
    sem_wait(&sem_jobs_en_ready);

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 3);
    pthread_mutex_unlock(&mutex_cola_ready);

    detener_planificador_largo_plazo();
    destruir_colas_estados();
}

static void test_respeto_grado_multiprogramacion(void) {
    // Grado de multiprogramación = 1
    inicializar_colas_estados(1);
    planificador_set_proximo_jid(1);
    iniciar_planificador_largo_plazo(5000.0);

    uint32_t jid1 = planificador_crear_job("scripts/job1.asm");
    uint32_t jid2 = planificador_crear_job("scripts/job2.asm");
    CU_ASSERT_EQUAL(jid1, 1);
    CU_ASSERT_EQUAL(jid2, 2);

    // Solo el primer job debe poder ingresar a READY
    sem_wait(&sem_jobs_en_ready);

    // Dar un breve tiempo para verificar que el segundo no pasa porque el grado es 1
    usleep(20000); // 20ms

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 1);
    pthread_mutex_unlock(&mutex_cola_ready);

    pthread_mutex_lock(&mutex_cola_new);
    CU_ASSERT_EQUAL(queue_size(cola_new), 1);
    pthread_mutex_unlock(&mutex_cola_new);

    // Simulamos la liberación de cupo de multiprogramación (ej. fin de un job)
    sem_post(&sem_multiprogramacion);

    // Ahora el segundo job debe transicionar
    sem_wait(&sem_jobs_en_ready);

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 2);
    pthread_mutex_unlock(&mutex_cola_ready);

    pthread_mutex_lock(&mutex_cola_new);
    CU_ASSERT_EQUAL(queue_size(cola_new), 0);
    pthread_mutex_unlock(&mutex_cola_new);

    detener_planificador_largo_plazo();
    destruir_colas_estados();
}

int main(void) {
    planificador_logger = log_create("test_planificador.log", "TEST", 0, LOG_LEVEL_INFO);

    if (CUE_SUCCESS != CU_initialize_registry()) {
        log_destroy(planificador_logger);
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_Planificador_Largo_Plazo", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        log_destroy(planificador_logger);
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_inicializar_y_destruir_colas", test_inicializar_y_destruir_colas)) ||
        (NULL == CU_add_test(suite, "test_transicion_job0_new_a_ready", test_transicion_job0_new_a_ready)) ||
        (NULL == CU_add_test(suite, "test_planificador_crear_job_incremental", test_planificador_crear_job_incremental)) ||
        (NULL == CU_add_test(suite, "test_respeto_grado_multiprogramacion", test_respeto_grado_multiprogramacion))) {
        CU_cleanup_registry();
        log_destroy(planificador_logger);
        return CU_get_error();
    }

    CU_basic_set_mode(CU_BRM_VERBOSE);
    CU_basic_run_tests();

    unsigned int fails = CU_get_number_of_failures();
    CU_cleanup_registry();
    log_destroy(planificador_logger);

    return (fails == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
