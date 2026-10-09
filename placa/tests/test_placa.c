#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <CUnit/Basic.h>
#include <commons/config.h>
#include <commons/log.h>
#include <utils/utils.h>
#include "../src/placa_utils.h"

t_config* placa_config = NULL;
t_log*    placa_logger = NULL;

static void test_placa_registrar_y_obtener_instrucciones(void) {
    const char* path_temp = "/tmp/test_placa_script.asm";
    FILE* f = fopen(path_temp, "w");
    CU_ASSERT_PTR_NOT_NULL_FATAL(f);
    fprintf(f, "SET AX 10\n");
    fprintf(f, "SUM AX 5\n");
    fprintf(f, "EXIT\n");
    fclose(f);

    placa_inicializar_estructuras();

    placa_registrar_job(10, path_temp);

    char* inst0 = placa_obtener_instruccion(10, 0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(inst0);
    CU_ASSERT_STRING_EQUAL(inst0, "SET AX 10");
    free(inst0);

    char* inst1 = placa_obtener_instruccion(10, 1);
    CU_ASSERT_PTR_NOT_NULL_FATAL(inst1);
    CU_ASSERT_STRING_EQUAL(inst1, "SUM AX 5");
    free(inst1);

    char* inst2 = placa_obtener_instruccion(10, 2);
    CU_ASSERT_PTR_NOT_NULL_FATAL(inst2);
    CU_ASSERT_STRING_EQUAL(inst2, "EXIT");
    free(inst2);

    // Pasado el final del archivo
    char* inst3 = placa_obtener_instruccion(10, 3);
    CU_ASSERT_PTR_NOT_NULL_FATAL(inst3);
    CU_ASSERT_STRING_EQUAL(inst3, "EXIT");
    free(inst3);

    // Job no registrado que no existe
    char* inst_inexistente = placa_obtener_instruccion(999, 0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(inst_inexistente);
    CU_ASSERT_STRING_EQUAL(inst_inexistente, "EXIT");
    free(inst_inexistente);

    placa_destruir_estructuras();
    unlink(path_temp);
}

static void test_placa_socket_fetch(void) {
    const char* path_temp = "/tmp/test_placa_sock.asm";
    FILE* f = fopen(path_temp, "w");
    CU_ASSERT_PTR_NOT_NULL_FATAL(f);
    fprintf(f, "NOOP\n");
    fprintf(f, "EXIT\n");
    fclose(f);

    placa_inicializar_estructuras();
    placa_registrar_job(25, path_temp);

    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
    cliente->socket = sv[0];
    cliente->modulo = CORE;
    strcpy(cliente->nombre, "CORE_TEST");

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, cliente);

    // Enviar FETCH_INSTRUCCION para PC 0
    enviar_fetch_instruccion(sv[1], 25, 0);
    char* resp0 = recibir_respuesta_instruccion(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(resp0);
    CU_ASSERT_STRING_EQUAL(resp0, "NOOP");
    free(resp0);

    // Enviar FETCH_INSTRUCCION para PC 1
    enviar_fetch_instruccion(sv[1], 25, 1);
    char* resp1 = recibir_respuesta_instruccion(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(resp1);
    CU_ASSERT_STRING_EQUAL(resp1, "EXIT");
    free(resp1);

    close(sv[1]);
    pthread_join(hilo_cliente, NULL);

    placa_destruir_estructuras();
    unlink(path_temp);
}

int main(void) {
    placa_logger = log_create("test_placa.log", "TEST_PLACA", 0, LOG_LEVEL_DEBUG);

    if (CUE_SUCCESS != CU_initialize_registry()) {
        log_destroy(placa_logger);
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_Placa_Fetch", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        log_destroy(placa_logger);
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_placa_registrar_y_obtener_instrucciones", test_placa_registrar_y_obtener_instrucciones)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_fetch", test_placa_socket_fetch))) {
        CU_cleanup_registry();
        log_destroy(placa_logger);
        return CU_get_error();
    }

    CU_basic_set_mode(CU_BRM_VERBOSE);
    CU_basic_run_tests();

    unsigned int fails = CU_get_number_of_failures();
    CU_cleanup_registry();
    log_destroy(placa_logger);

    return (fails == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
