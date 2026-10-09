#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <CUnit/Basic.h>
#include <commons/log.h>
#include <utils/utils.h>
#include "../src/core_utils.h"

static t_log* test_logger = NULL;

static void test_registros_y_operandos(void) {
    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 1;

    // Probar escritura y lectura de registros
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "AX", 100));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "BX", 200));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "CX", 300));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "DX", 400));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "PC", 5));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P0", 1024));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P1", 2048));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P2", 3072));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P3", 4096));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P4", 5120));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "P5", 6144));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "E1", 11));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "E2", 22));
    CU_ASSERT_TRUE(core_escribir_registro(&ctx.registros, "E3", 33));

    uint32_t val = 0;
    CU_ASSERT_TRUE(core_leer_registro(&ctx.registros, "ax", &val));
    CU_ASSERT_EQUAL(val, 100);
    CU_ASSERT_TRUE(core_leer_registro(&ctx.registros, "bx", &val));
    CU_ASSERT_EQUAL(val, 200);
    CU_ASSERT_TRUE(core_leer_registro(&ctx.registros, "p0", &val));
    CU_ASSERT_EQUAL(val, 1024);
    CU_ASSERT_TRUE(core_leer_registro(&ctx.registros, "pc", &val));
    CU_ASSERT_EQUAL(val, 5);

    // Registro inexistente
    CU_ASSERT_FALSE(core_leer_registro(&ctx.registros, "INVENTADO", &val));
    CU_ASSERT_FALSE(core_escribir_registro(&ctx.registros, "INVENTADO", 999));

    // Probar evaluación de operandos (registro vs numérico)
    uint32_t op_val = 0;
    CU_ASSERT_TRUE(core_obtener_valor_operando(&ctx.registros, "AX", &op_val));
    CU_ASSERT_EQUAL(op_val, 100);
    CU_ASSERT_TRUE(core_obtener_valor_operando(&ctx.registros, "12345", &op_val));
    CU_ASSERT_EQUAL(op_val, 12345);
    CU_ASSERT_TRUE(core_obtener_valor_operando(&ctx.registros, "0", &op_val));
    CU_ASSERT_EQUAL(op_val, 0);
    CU_ASSERT_FALSE(core_obtener_valor_operando(&ctx.registros, "NO_ES_NUMERO", &op_val));
}

static void test_instrucciones_basicas(void) {
    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 2;

    bool pc_mod = false;

    // 1. NOOP
    t_core_resultado_instruccion res = core_ejecutar_instruccion(&ctx, "NOOP", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);

    // 2. SET AX 50
    res = core_ejecutar_instruccion(&ctx, "SET AX 50", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.ax, 50);

    // 3. SET BX AX
    res = core_ejecutar_instruccion(&ctx, "SET BX AX", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.bx, 50);

    // 4. SUM AX 25
    res = core_ejecutar_instruccion(&ctx, "SUM AX 25", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.ax, 75);

    // 5. SUM AX BX (75 + 50 = 125)
    res = core_ejecutar_instruccion(&ctx, "SUM AX BX", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.ax, 125);

    // 6. SUB AX 25 (125 - 25 = 100)
    res = core_ejecutar_instruccion(&ctx, "SUB AX 25", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.ax, 100);

    // 7. SUB AX BX (100 - 50 = 50)
    res = core_ejecutar_instruccion(&ctx, "SUB AX BX", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.ax, 50);

    // 8. JNZ con condición verdadera (AX == 50 != 0) -> Salta a 20
    res = core_ejecutar_instruccion(&ctx, "JNZ AX 20", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_TRUE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.pc, 20);

    // 9. JNZ con condición falsa (CX == 0) -> No salta
    res = core_ejecutar_instruccion(&ctx, "JNZ CX 99", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.pc, 20);

    // 10. EXIT
    res = core_ejecutar_instruccion(&ctx, "EXIT", &pc_mod, test_logger);
    CU_ASSERT_EQUAL(res, CORE_RESULT_EXIT);
    CU_ASSERT_FALSE(pc_mod);
}

typedef struct {
    int socket;
    const char** script;
    int lineas;
} t_mock_placa_args;

static void* mock_placa_server(void* arg) {
    t_mock_placa_args* args = (t_mock_placa_args*) arg;
    int sock = args->socket;

    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        if (cod_op == FETCH_INSTRUCCION) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;

            uint32_t jid = 0, pc = 0;
            deserializar_fetch_instruccion(buf->stream, buf->size, &jid, &pc);
            eliminar_buffer(buf);

            const char* respuesta = "EXIT";
            if ((int)pc < args->lineas) {
                respuesta = args->script[pc];
            }

            enviar_respuesta_instruccion(sock, respuesta);
            if (strcmp(respuesta, "EXIT") == 0) {
                break;
            }
        }
    }
    return NULL;
}

static void test_ciclo_instruccion_completo_con_mock_placa(void) {
    int sv_placa[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);

    const char* script[] = {
        "SET AX 3",   // PC 0: AX = 3
        "SET BX 10",  // PC 1: BX = 10
        "SUM BX 5",   // PC 2: BX += 5
        "SUB AX 1",   // PC 3: AX -= 1
        "JNZ AX 2",   // PC 4: Si AX != 0, PC = 2
        "EXIT"        // PC 5: Fin
    };

    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };

    pthread_t hilo_placa;
    pthread_create(&hilo_placa, NULL, mock_placa_server, &args);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 42;
    ctx.registros.pc = 0;

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, -1, sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(hilo_placa, NULL);
    close(sv_placa[0]);

    CU_ASSERT_EQUAL(motivo, MOTIVO_EXIT);
    CU_ASSERT_EQUAL(ctx.registros.ax, 0);
    CU_ASSERT_EQUAL(ctx.registros.bx, 25); // 10 + 5*3 = 25
    CU_ASSERT_EQUAL(ctx.registros.pc, 5);  // EXIT no incrementa PC
}

static void test_interrupcion(void) {
    int sv_placa[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);

    const char* script[] = {
        "NOOP",
        "NOOP",
        "NOOP",
        "EXIT"
    };

    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };

    pthread_t hilo_placa;
    pthread_create(&hilo_placa, NULL, mock_placa_server, &args);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 99;
    ctx.registros.pc = 0;

    // Forzar interrupción pendiente
    core_set_interrupcion_pendiente(true);

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, -1, sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(hilo_placa, NULL);
    close(sv_placa[0]);

    CU_ASSERT_EQUAL(motivo, MOTIVO_QUANTUM);
    CU_ASSERT_EQUAL(ctx.registros.pc, 1); // Ejecutó la primera instrucción y luego interrupción
}

int main(void) {
    test_logger = log_create("test_core.log", "TEST_CORE", 0, LOG_LEVEL_DEBUG);

    if (CUE_SUCCESS != CU_initialize_registry()) {
        log_destroy(test_logger);
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_Core_Ciclo_Instruccion", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        log_destroy(test_logger);
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_registros_y_operandos", test_registros_y_operandos)) ||
        (NULL == CU_add_test(suite, "test_instrucciones_basicas", test_instrucciones_basicas)) ||
        (NULL == CU_add_test(suite, "test_ciclo_instruccion_completo_con_mock_placa", test_ciclo_instruccion_completo_con_mock_placa)) ||
        (NULL == CU_add_test(suite, "test_interrupcion", test_interrupcion))) {
        CU_cleanup_registry();
        log_destroy(test_logger);
        return CU_get_error();
    }

    CU_basic_set_mode(CU_BRM_VERBOSE);
    CU_basic_run_tests();

    unsigned int fails = CU_get_number_of_failures();
    CU_cleanup_registry();
    log_destroy(test_logger);

    return (fails == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
