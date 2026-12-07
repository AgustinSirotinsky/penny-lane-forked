#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <CUnit/Basic.h>
#include <commons/log.h>
#include <commons/config.h>
#include "../src/colas_estados.h"
#include "../src/planificador_largo_plazo.h"
#include "../src/planificador_corto_plazo.h"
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
double HRRN_ALFA = 0.5;
pthread_mutex_t mutex_socket_placa = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_socket_storage = PTHREAD_MUTEX_INITIALIZER;

// --- Tests de Largo Plazo (SSO-10) ---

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

    t_pcb* pcb_0 = pcb_create(0, "scripts/job0.asm", 10000.0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_0);
    CU_ASSERT_EQUAL(pcb_0->estado, ESTADO_NEW);

    pthread_mutex_lock(&mutex_cola_new);
    queue_push(cola_new, pcb_0);
    pthread_mutex_unlock(&mutex_cola_new);

    sem_post(&sem_jobs_en_new);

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
    inicializar_colas_estados(1);
    planificador_set_proximo_jid(1);
    iniciar_planificador_largo_plazo(5000.0);

    uint32_t jid1 = planificador_crear_job("scripts/job1.asm");
    uint32_t jid2 = planificador_crear_job("scripts/job2.asm");
    CU_ASSERT_EQUAL(jid1, 1);
    CU_ASSERT_EQUAL(jid2, 2);

    sem_wait(&sem_jobs_en_ready);
    usleep(20000); // 20ms

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 1);
    pthread_mutex_unlock(&mutex_cola_ready);

    pthread_mutex_lock(&mutex_cola_new);
    CU_ASSERT_EQUAL(queue_size(cola_new), 1);
    pthread_mutex_unlock(&mutex_cola_new);

    sem_post(&sem_multiprogramacion);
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

// --- Tests de Corto Plazo FIFO (SSO-11) ---

static void test_corto_plazo_despacho_fifo_y_retorno_exit(void) {
    inicializar_colas_estados(2);
    inicializar_planificador_corto_plazo();

    int fds[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);

    // Registrar fds[0] como Core conectado en Planificador
    planificador_registrar_core(fds[0]);

    // Iniciar hilo despachador de corto plazo
    int res = iniciar_hilo_planificador_corto_plazo();
    CU_ASSERT_EQUAL_FATAL(res, 0);

    // Crear un Job en estado READY
    t_pcb* pcb = pcb_create(42, "scripts/test_fifo.asm", 5000.0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb);
    pcb->estado = ESTADO_READY;
    pcb->tiempo_llegada_ready = 1000;

    pthread_mutex_lock(&mutex_cola_ready);
    queue_push(cola_ready, pcb);
    pthread_mutex_unlock(&mutex_cola_ready);

    // Notificar al planificador de corto plazo
    sem_post(&sem_jobs_en_ready);

    // Mock del Core en fds[1]: recibir DESPACHO_JOB
    int cod_op = 0;
    int bytes = recv(fds[1], &cod_op, sizeof(int), MSG_WAITALL);
    CU_ASSERT_EQUAL(bytes, sizeof(int));
    CU_ASSERT_EQUAL(cod_op, DESPACHO_JOB);

    t_buffer* buffer = recibir_buffer(fds[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buffer);
    CU_ASSERT_EQUAL(buffer->size, 60);

    t_contexto_ejecucion* ctx = deserializar_contexto(buffer->stream);
    CU_ASSERT_PTR_NOT_NULL_FATAL(ctx);
    CU_ASSERT_EQUAL(ctx->jid, 42);
    eliminar_buffer(buffer);

    // Simular que el Core ejecuta instrucciones y actualiza registros
    ctx->registros.pc = 15;
    ctx->registros.ax = 999;

    // Enviar DESALOJO_JOB con motivo MOTIVO_EXIT
    enviar_desalojo_job(fds[1], ctx, MOTIVO_EXIT);
    contexto_destroy(ctx);

    // Esperar a que el hilo despachador procese el desalojo
    for (int i = 0; i < 50; i++) {
        pthread_mutex_lock(&mutex_cola_exit);
        int exit_count = queue_size(cola_exit);
        pthread_mutex_unlock(&mutex_cola_exit);
        if (exit_count == 1) break;
        usleep(5000); // 5ms
    }

    // Verificaciones de estado y métricas
    pthread_mutex_lock(&mutex_cola_exec);
    CU_ASSERT_EQUAL(queue_size(cola_exec), 0);
    pthread_mutex_unlock(&mutex_cola_exec);

    pthread_mutex_lock(&mutex_cola_exit);
    CU_ASSERT_EQUAL(queue_size(cola_exit), 1);
    t_pcb* pcb_exit = (t_pcb*) queue_peek(cola_exit);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_exit);
    CU_ASSERT_EQUAL(pcb_exit->jid, 42);
    CU_ASSERT_EQUAL(pcb_exit->estado, ESTADO_EXIT);
    CU_ASSERT_EQUAL(pcb_exit->registros.pc, 15);
    CU_ASSERT_EQUAL(pcb_exit->registros.ax, 999);
    CU_ASSERT_EQUAL(pcb_exit->transiciones_ready_exec, 1);
    CU_ASSERT_TRUE(pcb_exit->tiempo_fin > 0);
    CU_ASSERT_TRUE(pcb_exit->tiempo_espera_ready_total > 0);
    pthread_mutex_unlock(&mutex_cola_exit);

    // El Core debe haber sido liberado y retornado a cores_libres
    pthread_mutex_lock(&mutex_cores_libres);
    CU_ASSERT_EQUAL(queue_size(cores_libres), 1);
    pthread_mutex_unlock(&mutex_cores_libres);

    int sem_val = 0;
    sem_getvalue(&sem_cores_disponibles, &sem_val);
    CU_ASSERT_EQUAL(sem_val, 1);

    // Limpieza
    close(fds[1]);
    detener_planificador_corto_plazo();
    destruir_planificador_corto_plazo();
    destruir_colas_estados();
}

static void test_corto_plazo_orden_fifo_multiples_jobs(void) {
    inicializar_colas_estados(3);
    inicializar_planificador_corto_plazo();

    int fds[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    planificador_registrar_core(fds[0]);

    iniciar_hilo_planificador_corto_plazo();

    // Encolar Job 10 y luego Job 20 en READY
    t_pcb* pcb1 = pcb_create(10, "script1.asm", 5000.0);
    pcb1->estado = ESTADO_READY;
    t_pcb* pcb2 = pcb_create(20, "script2.asm", 5000.0);
    pcb2->estado = ESTADO_READY;

    pthread_mutex_lock(&mutex_cola_ready);
    queue_push(cola_ready, pcb1);
    queue_push(cola_ready, pcb2);
    pthread_mutex_unlock(&mutex_cola_ready);

    sem_post(&sem_jobs_en_ready);
    sem_post(&sem_jobs_en_ready);

    // El primer Job despachado al Core DEBE ser el 10 (FIFO)
    int cod_op1 = 0;
    recv(fds[1], &cod_op1, sizeof(int), MSG_WAITALL);
    CU_ASSERT_EQUAL(cod_op1, DESPACHO_JOB);
    t_buffer* buf1 = recibir_buffer(fds[1]);
    t_contexto_ejecucion* ctx1 = deserializar_contexto(buf1->stream);
    CU_ASSERT_EQUAL(ctx1->jid, 10);
    eliminar_buffer(buf1);

    // Core finaliza Job 10 con EXIT
    enviar_desalojo_job(fds[1], ctx1, MOTIVO_EXIT);
    contexto_destroy(ctx1);

    // Ahora el Core queda libre y debe recibir el Job 20 (FIFO)
    int cod_op2 = 0;
    recv(fds[1], &cod_op2, sizeof(int), MSG_WAITALL);
    CU_ASSERT_EQUAL(cod_op2, DESPACHO_JOB);
    t_buffer* buf2 = recibir_buffer(fds[1]);
    t_contexto_ejecucion* ctx2 = deserializar_contexto(buf2->stream);
    CU_ASSERT_EQUAL(ctx2->jid, 20);
    eliminar_buffer(buf2);

    enviar_desalojo_job(fds[1], ctx2, MOTIVO_EXIT);
    contexto_destroy(ctx2);

    // Esperar a que ambos estén en EXIT
    for (int i = 0; i < 50; i++) {
        pthread_mutex_lock(&mutex_cola_exit);
        int exit_count = queue_size(cola_exit);
        pthread_mutex_unlock(&mutex_cola_exit);
        if (exit_count == 2) break;
        usleep(5000);
    }

    pthread_mutex_lock(&mutex_cola_exit);
    CU_ASSERT_EQUAL(queue_size(cola_exit), 2);
    pthread_mutex_unlock(&mutex_cola_exit);

    close(fds[1]);
    detener_planificador_corto_plazo();
    destruir_planificador_corto_plazo();
    destruir_colas_estados();
}

static void test_corto_plazo_desconexion_core(void) {
    inicializar_colas_estados(2);
    inicializar_planificador_corto_plazo();

    int fds[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    planificador_registrar_core(fds[0]);

    iniciar_hilo_planificador_corto_plazo();

    t_pcb* pcb = pcb_create(99, "crash.asm", 5000.0);
    pcb->estado = ESTADO_READY;

    pthread_mutex_lock(&mutex_cola_ready);
    queue_push(cola_ready, pcb);
    pthread_mutex_unlock(&mutex_cola_ready);
    sem_post(&sem_jobs_en_ready);

    // Recibir despacho en fds[1]
    int cod_op = 0;
    recv(fds[1], &cod_op, sizeof(int), MSG_WAITALL);
    CU_ASSERT_EQUAL(cod_op, DESPACHO_JOB);
    t_buffer* buf = recibir_buffer(fds[1]);
    eliminar_buffer(buf);

    // Simular desconexión abrupta del Core
    close(fds[1]);

    // Esperar a que el hilo detecte la desconexión y devuelva el Job a READY
    for (int i = 0; i < 50; i++) {
        pthread_mutex_lock(&mutex_cola_ready);
        int ready_count = queue_size(cola_ready);
        pthread_mutex_unlock(&mutex_cola_ready);
        if (ready_count == 1) break;
        usleep(5000);
    }

    pthread_mutex_lock(&mutex_cola_ready);
    CU_ASSERT_EQUAL(queue_size(cola_ready), 1);
    t_pcb* pcb_recuperado = (t_pcb*) queue_peek(cola_ready);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_recuperado);
    CU_ASSERT_EQUAL(pcb_recuperado->jid, 99);
    CU_ASSERT_EQUAL(pcb_recuperado->estado, ESTADO_READY);
    pthread_mutex_unlock(&mutex_cola_ready);

    detener_planificador_corto_plazo();
    destruir_planificador_corto_plazo();
    destruir_colas_estados();
}

int main(void) {
    planificador_logger = log_create("test_planificador.log", "TEST", 0, LOG_LEVEL_INFO);

    if (CUE_SUCCESS != CU_initialize_registry()) {
        log_destroy(planificador_logger);
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_Planificador", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        log_destroy(planificador_logger);
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_inicializar_y_destruir_colas", test_inicializar_y_destruir_colas)) ||
        (NULL == CU_add_test(suite, "test_transicion_job0_new_a_ready", test_transicion_job0_new_a_ready)) ||
        (NULL == CU_add_test(suite, "test_planificador_crear_job_incremental", test_planificador_crear_job_incremental)) ||
        (NULL == CU_add_test(suite, "test_respeto_grado_multiprogramacion", test_respeto_grado_multiprogramacion)) ||
        (NULL == CU_add_test(suite, "test_corto_plazo_despacho_fifo_y_retorno_exit", test_corto_plazo_despacho_fifo_y_retorno_exit)) ||
        (NULL == CU_add_test(suite, "test_corto_plazo_orden_fifo_multiples_jobs", test_corto_plazo_orden_fifo_multiples_jobs)) ||
        (NULL == CU_add_test(suite, "test_corto_plazo_desconexion_core", test_corto_plazo_desconexion_core))) {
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
