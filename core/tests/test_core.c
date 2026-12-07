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
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) {
                eliminar_buffer(buf);
            }
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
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

// --- Nuevos Tests para SSO-16 (MMU y Traducción) ---

static void* mock_placa_mmu_server(void* arg) {
    int sock = *(int*)arg;
    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        if (cod_op == PLACA_OBTENER_MARCO) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, nro_pag = 0;
            deserializar_placa_obtener_marco(buf->stream, buf->size, &jid, &nro_pag);
            eliminar_buffer(buf);

            int32_t marco_ret = -1;
            if (nro_pag == 2) {
                marco_ret = 5; // Pág 2 -> Marco 5
            } else if (nro_pag == 0) {
                marco_ret = 10;
            } else if (nro_pag == 1) {
                marco_ret = 20;
            }
            enviar_placa_respuesta_marco(sock, marco_ret);
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
        }
    }
    return NULL;
}

static void test_mmu_traduccion_y_offset(void) {
    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    pthread_t th;
    pthread_create(&th, NULL, mock_placa_mmu_server, &sv[0]);

    t_mmu_traduccion trad;
    uint32_t pag_fault = 0;
    // DL = 140, TAM_PAGINA = 64 -> Pág = 140 / 64 = 2, Offset = 140 % 64 = 12
    // Marco = 5 -> DF = (5 * 64) + 12 = 332
    bool ok = mmu_traducir_direccion(1, 140, sv[1], 64, &trad, &pag_fault, test_logger);

    CU_ASSERT_TRUE(ok);
    CU_ASSERT_EQUAL(trad.nro_pagina, 2);
    CU_ASSERT_EQUAL(trad.desplazamiento, 12);
    CU_ASSERT_EQUAL(trad.nro_marco, 5);
    CU_ASSERT_EQUAL(trad.dir_fisica, 332);

    close(sv[1]);
    pthread_join(th, NULL);
    close(sv[0]);
}

typedef struct {
    int socket;
    uint32_t df1;
    uint32_t tam1;
    char data1[32];
    uint32_t df2;
    uint32_t tam2;
    char data2[32];
} t_mock_particionado_args;

static void* mock_placa_particionado_server(void* arg) {
    t_mock_particionado_args* args = (t_mock_particionado_args*)arg;
    int sock = args->socket;
    int escrituras_vistas = 0;

    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        if (cod_op == PLACA_OBTENER_MARCO) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, nro_pag = 0;
            deserializar_placa_obtener_marco(buf->stream, buf->size, &jid, &nro_pag);
            eliminar_buffer(buf);

            int32_t marco = (nro_pag == 0) ? 10 : 20;
            enviar_placa_respuesta_marco(sock, marco);
            continue;
        }

        if (cod_op == PLACA_ESCRIBIR_MEMORIA) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, df = 0, tam = 0;
            void* bytes_recibidos = NULL;
            deserializar_placa_escribir_memoria(buf->stream, buf->size, &jid, &df, &tam, &bytes_recibidos);
            eliminar_buffer(buf);

            if (escrituras_vistas == 0) {
                args->df1 = df;
                args->tam1 = tam;
                if (bytes_recibidos != NULL) {
                    memcpy(args->data1, bytes_recibidos, tam);
                }
            } else if (escrituras_vistas == 1) {
                args->df2 = df;
                args->tam2 = tam;
                if (bytes_recibidos != NULL) {
                    memcpy(args->data2, bytes_recibidos, tam);
                }
            }
            if (bytes_recibidos != NULL) free(bytes_recibidos);
            escrituras_vistas++;

            enviar_placa_respuesta_escribir(sock, OPERACION_OK);
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
        }
    }
    return NULL;
}

static void test_mmu_acceso_particionado_dos_paginas(void) {
    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_mock_particionado_args args;
    memset(&args, 0, sizeof(args));
    args.socket = sv[0];

    pthread_t th;
    pthread_create(&th, NULL, mock_placa_particionado_server, &args);

    // Escribir 10 bytes arrancando en DL 60 (tam_pagina = 64)
    // Chunk 1: DL 60..63 -> Pág 0 (Marco 10 -> DF: 10*64 + 60 = 700), Tamaño 4
    // Chunk 2: DL 64..69 -> Pág 1 (Marco 20 -> DF: 20*64 + 0 = 1280), Tamaño 6
    const char datos[10] = "0123456789";
    uint32_t pf = 0;
    t_mmu_resultado res = mmu_escribir_memoria(1, 60, 10, datos, sv[1], 64, &pf, test_logger);

    CU_ASSERT_EQUAL(res, MMU_RESULT_OK);

    close(sv[1]);
    pthread_join(th, NULL);
    close(sv[0]);

    CU_ASSERT_EQUAL(args.df1, 700);
    CU_ASSERT_EQUAL(args.tam1, 4);
    CU_ASSERT_NSTRING_EQUAL(args.data1, "0123", 4);

    CU_ASSERT_EQUAL(args.df2, 1280);
    CU_ASSERT_EQUAL(args.tam2, 6);
    CU_ASSERT_NSTRING_EQUAL(args.data2, "456789", 6);
}

static void* mock_placa_pf_server(void* arg) {
    int sock = *(int*)arg;
    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        if (cod_op == FETCH_INSTRUCCION) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            // La instrucción a ejecutar lee de la dirección lógica 100
            enviar_respuesta_instruccion(sock, "READ AX 100");
            continue;
        }

        if (cod_op == PLACA_OBTENER_MARCO) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            // Simular Page Fault devolviendo marco -1
            enviar_placa_respuesta_marco(sock, -1);
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
        }
    }
    return NULL;
}

static void test_mmu_page_fault_y_preservacion_pc(void) {
    int sv_placa[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);

    pthread_t th;
    pthread_create(&th, NULL, mock_placa_pf_server, &sv_placa[0]);

    core_set_tam_pagina(64);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 77;
    ctx.registros.pc = 0;

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, -1, sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(th, NULL);
    close(sv_placa[0]);

    // 1. Debe haber retornado Page Fault
    CU_ASSERT_EQUAL(motivo, MOTIVO_PAGE_FAULT);
    // 2. Program Counter NO debe haberse incrementado: se preserva en 0
    CU_ASSERT_EQUAL(ctx.registros.pc, 0);
    // 3. Página fallida debe ser 100 / 64 = 1
    CU_ASSERT_EQUAL(core_get_ultima_pagina_fallida(), 1);

    // 4. Probar serialización de desalojo con parámetro (68 bytes)
    int sv_planif[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_planif), 0);
    enviar_desalojo_job_con_parametro(sv_planif[1], &ctx, motivo, 1);

    int op = 0;
    recv(sv_planif[0], &op, sizeof(int), MSG_WAITALL);
    CU_ASSERT_EQUAL(op, DESALOJO_JOB);

    t_buffer* b = recibir_buffer(sv_planif[0]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(b);

    t_motivo_desalojo mot_rec = 0;
    t_contexto_ejecucion* ctx_rec = deserializar_desalojo(b->stream, &mot_rec);
    uint32_t param_rec = 0;
    bool ok_param = deserializar_desalojo_parametro(b->stream, b->size, &param_rec);
    eliminar_buffer(b);

    CU_ASSERT_TRUE(ok_param);
    CU_ASSERT_PTR_NOT_NULL_FATAL(ctx_rec);
    CU_ASSERT_EQUAL(mot_rec, MOTIVO_PAGE_FAULT);
    CU_ASSERT_EQUAL(param_rec, 1);
    CU_ASSERT_EQUAL(ctx_rec->jid, 77);
    CU_ASSERT_EQUAL(ctx_rec->registros.pc, 0);

    contexto_destroy(ctx_rec);
    close(sv_planif[0]);
    close(sv_planif[1]);
}

static void* mock_placa_forward_server(void* arg) {
    int sock = *(int*)arg;
    uint32_t val_p0 = 5;
    uint32_t val_p1 = 10;
    uint32_t val_escrito = 0;

    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        if (cod_op == PLACA_OBTENER_MARCO) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, nro_pag = 0;
            deserializar_placa_obtener_marco(buf->stream, buf->size, &jid, &nro_pag);
            eliminar_buffer(buf);
            enviar_placa_respuesta_marco(sock, nro_pag); // Marco == Pág
            continue;
        }

        if (cod_op == PLACA_LEER_MEMORIA) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, df = 0, tam = 0;
            deserializar_placa_leer_memoria(buf->stream, buf->size, &jid, &df, &tam);
            eliminar_buffer(buf);

            if (df == 0) {
                enviar_placa_respuesta_leer(sock, &val_p0, sizeof(uint32_t));
            } else if (df == 64) {
                enviar_placa_respuesta_leer(sock, &val_p1, sizeof(uint32_t));
            }
            continue;
        }

        if (cod_op == PLACA_ESCRIBIR_MEMORIA) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, df = 0, tam = 0;
            void* bytes = NULL;
            deserializar_placa_escribir_memoria(buf->stream, buf->size, &jid, &df, &tam, &bytes);
            eliminar_buffer(buf);
            if (bytes != NULL) {
                memcpy(&val_escrito, bytes, sizeof(uint32_t));
                free(bytes);
            }
            enviar_placa_respuesta_escribir(sock, OPERACION_OK);
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
        }
    }
    return NULL;
}

static void test_mmu_instruccion_forward_training(void) {
    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    pthread_t th;
    pthread_create(&th, NULL, mock_placa_forward_server, &sv[0]);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 88;
    ctx.registros.p0 = 0;    // DL 0 -> Pág 0 (valor 5)
    ctx.registros.p1 = 64;   // DL 64 -> Pág 1 (valor 10)
    ctx.registros.p2 = 128;  // DL 128 -> Pág 2 (salida)
    ctx.registros.bx = 100;  // Acumulador inicial = 100

    bool pc_mod = false;
    uint32_t pf = 0;
    // FORWARD P0 P1 P2 BX -> BX = 100 + (5 * 10) = 150, E3 = 150
    t_core_resultado_instruccion res = core_ejecutar_instruccion_mmu(&ctx, "FORWARD P0 P1 P2 BX",
                                                                   &pc_mod, sv[1], 64, &pf, test_logger);

    CU_ASSERT_EQUAL(res, CORE_RESULT_CONTINUAR);
    CU_ASSERT_FALSE(pc_mod);
    CU_ASSERT_EQUAL(ctx.registros.e1, 5);
    CU_ASSERT_EQUAL(ctx.registros.e2, 10);
    CU_ASSERT_EQUAL(ctx.registros.bx, 150);
    CU_ASSERT_EQUAL(ctx.registros.e3, 150);

    close(sv[1]);
    pthread_join(th, NULL);
    close(sv[0]);
}

// --- Tests para SSO-32 (Syscalls SAVE_CHECKPOINT, LOAD_CHECKPOINT y DELETE_CHECKPOINT) ---

static void* mock_placa_checkpoints_server(void* arg) {
    t_mock_placa_args* args = (t_mock_placa_args*)arg;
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
            continue;
        }

        if (cod_op == PLACA_OBTENER_MARCO) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf == NULL) break;
            uint32_t jid = 0, nro_pag = 0;
            deserializar_placa_obtener_marco(buf->stream, buf->size, &jid, &nro_pag);
            eliminar_buffer(buf);

            int32_t marco = (nro_pag == 0) ? 10 : ((nro_pag == 1) ? 20 : (int32_t)nro_pag);
            enviar_placa_respuesta_marco(sock, marco);
            continue;
        }

        if (cod_op == PLACA_DESLOCKEO_PAGINAS) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_deslockeo(sock, OPERACION_OK);
            continue;
        }
    }
    return NULL;
}

static void test_syscall_save_checkpoint_y_desalojo(void) {
    int sv_placa[2];
    int sv_planif[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_planif), 0);

    const char* script[] = {
        "SET P0 60",                        // PC 0
        "SET BX 10",                        // PC 1
        "SAVE_CHECKPOINT modelo7 P0 BX",    // PC 2 -> Bloquea y corta ciclo; PC pasa a 3
        "SET AX 999",                       // PC 3 -> NO debe ejecutarse en esta ráfaga
        "EXIT"
    };

    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };

    pthread_t th_placa;
    pthread_create(&th_placa, NULL, mock_placa_checkpoints_server, &args);

    core_set_tam_pagina(64);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 50;
    ctx.registros.pc = 0;

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, sv_planif[1], sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(th_placa, NULL);
    close(sv_placa[0]);

    // 1. Verificar corte inmediato del ciclo con motivo SYSCALL e incremento efectivo del PC (2 -> 3)
    CU_ASSERT_EQUAL(motivo, MOTIVO_SYSCALL);
    CU_ASSERT_EQUAL(ctx.registros.pc, 3);
    CU_ASSERT_EQUAL(ctx.registros.p0, 60);
    CU_ASSERT_EQUAL(ctx.registros.bx, 10);
    CU_ASSERT_EQUAL(ctx.registros.ax, 0); // Verifica que SET AX 999 (PC 3) no se ejecutó

    // 2. Verificar paquete SYSCALL_BLOQUEANTE recibido por el Planificador
    int cod_op = 0;
    CU_ASSERT_EQUAL(recv(sv_planif[0], &cod_op, sizeof(int), MSG_WAITALL), (ssize_t)sizeof(int));
    CU_ASSERT_EQUAL(cod_op, SYSCALL_BLOQUEANTE);

    t_buffer* buf = recibir_buffer(sv_planif[0]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf);

    t_syscall_tipo tipo_rec = 0;
    t_contexto_ejecucion ctx_rec;
    char* nombre_rec = NULL;
    uint32_t tam_rec = 0;
    t_rango_direccion_fisica* rangos_rec = NULL;
    uint32_t cant_rangos_rec = 0;

    bool ok = deserializar_syscall_bloqueante(buf->stream, (uint32_t)buf->size,
                                              &tipo_rec, &ctx_rec, &nombre_rec,
                                              &tam_rec, &rangos_rec, &cant_rangos_rec);
    eliminar_buffer(buf);

    CU_ASSERT_TRUE_FATAL(ok);
    CU_ASSERT_EQUAL(tipo_rec, SYSCALL_TIPO_SAVE_CHECKPOINT);
    CU_ASSERT_EQUAL(ctx_rec.jid, 50);
    CU_ASSERT_EQUAL(ctx_rec.registros.pc, 3);
    CU_ASSERT_STRING_EQUAL(nombre_rec, "modelo7");
    CU_ASSERT_EQUAL(tam_rec, 10);
    CU_ASSERT_EQUAL(cant_rangos_rec, 2);
    CU_ASSERT_EQUAL(rangos_rec[0].direccion_fisica, 700);  // Marco 10 * 64 + 60
    CU_ASSERT_EQUAL(rangos_rec[0].tamanio, 4);
    CU_ASSERT_EQUAL(rangos_rec[1].direccion_fisica, 1280); // Marco 20 * 64 + 0
    CU_ASSERT_EQUAL(rangos_rec[1].tamanio, 6);

    free(nombre_rec);
    free(rangos_rec);
    close(sv_planif[0]);
    close(sv_planif[1]);
}

static void test_syscall_load_checkpoint_y_desalojo(void) {
    int sv_placa[2];
    int sv_planif[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_planif), 0);

    const char* script[] = {
        "NOOP",                             // PC 0
        "LOAD_CHECKPOINT modelo7 P0 BX",    // PC 1 -> Bloquea y corta ciclo; PC pasa a 2
        "SET CX 777",                       // PC 2 -> NO debe ejecutarse
        "EXIT"
    };

    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };

    pthread_t th_placa;
    pthread_create(&th_placa, NULL, mock_placa_checkpoints_server, &args);

    core_set_tam_pagina(64);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 51;
    ctx.registros.pc = 1;
    ctx.registros.p0 = 128; // Página 2 -> Marco 2 -> DF 128
    ctx.registros.bx = 64;

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, sv_planif[1], sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(th_placa, NULL);
    close(sv_placa[0]);

    CU_ASSERT_EQUAL(motivo, MOTIVO_SYSCALL);
    CU_ASSERT_EQUAL(ctx.registros.pc, 2);
    CU_ASSERT_EQUAL(ctx.registros.cx, 0);

    int cod_op = 0;
    CU_ASSERT_EQUAL(recv(sv_planif[0], &cod_op, sizeof(int), MSG_WAITALL), (ssize_t)sizeof(int));
    CU_ASSERT_EQUAL(cod_op, SYSCALL_BLOQUEANTE);

    t_buffer* buf = recibir_buffer(sv_planif[0]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf);

    t_syscall_tipo tipo_rec = 0;
    t_contexto_ejecucion ctx_rec;
    char* nombre_rec = NULL;
    uint32_t tam_rec = 0;
    t_rango_direccion_fisica* rangos_rec = NULL;
    uint32_t cant_rangos_rec = 0;

    bool ok = deserializar_syscall_bloqueante(buf->stream, (uint32_t)buf->size,
                                              &tipo_rec, &ctx_rec, &nombre_rec,
                                              &tam_rec, &rangos_rec, &cant_rangos_rec);
    eliminar_buffer(buf);

    CU_ASSERT_TRUE_FATAL(ok);
    CU_ASSERT_EQUAL(tipo_rec, SYSCALL_TIPO_LOAD_CHECKPOINT);
    CU_ASSERT_EQUAL(ctx_rec.jid, 51);
    CU_ASSERT_EQUAL(ctx_rec.registros.pc, 2);
    CU_ASSERT_STRING_EQUAL(nombre_rec, "modelo7");
    CU_ASSERT_EQUAL(tam_rec, 64);
    CU_ASSERT_EQUAL(cant_rangos_rec, 1);
    CU_ASSERT_EQUAL(rangos_rec[0].direccion_fisica, 128);
    CU_ASSERT_EQUAL(rangos_rec[0].tamanio, 64);

    free(nombre_rec);
    free(rangos_rec);
    close(sv_planif[0]);
    close(sv_planif[1]);
}

static void test_syscall_delete_checkpoint_y_desalojo(void) {
    int sv_placa[2];
    int sv_planif[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_planif), 0);

    const char* script[] = {
        "NOOP",                         // PC 0
        "NOOP",                         // PC 1
        "DELETE_CHECKPOINT modelo7",    // PC 2 -> Bloquea y corta ciclo; PC pasa a 3
        "SET DX 555",                   // PC 3 -> NO debe ejecutarse
        "EXIT"
    };

    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };

    pthread_t th_placa;
    pthread_create(&th_placa, NULL, mock_placa_checkpoints_server, &args);

    t_contexto_ejecucion ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.jid = 52;
    ctx.registros.pc = 2;

    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(&ctx, sv_planif[1], sv_placa[1], test_logger);

    close(sv_placa[1]);
    pthread_join(th_placa, NULL);
    close(sv_placa[0]);

    CU_ASSERT_EQUAL(motivo, MOTIVO_SYSCALL);
    CU_ASSERT_EQUAL(ctx.registros.pc, 3);
    CU_ASSERT_EQUAL(ctx.registros.dx, 0);

    int cod_op = 0;
    CU_ASSERT_EQUAL(recv(sv_planif[0], &cod_op, sizeof(int), MSG_WAITALL), (ssize_t)sizeof(int));
    CU_ASSERT_EQUAL(cod_op, SYSCALL_BLOQUEANTE);

    t_buffer* buf = recibir_buffer(sv_planif[0]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf);

    t_syscall_tipo tipo_rec = 0;
    t_contexto_ejecucion ctx_rec;
    char* nombre_rec = NULL;
    uint32_t tam_rec = 999;
    t_rango_direccion_fisica* rangos_rec = NULL;
    uint32_t cant_rangos_rec = 999;

    bool ok = deserializar_syscall_bloqueante(buf->stream, (uint32_t)buf->size,
                                              &tipo_rec, &ctx_rec, &nombre_rec,
                                              &tam_rec, &rangos_rec, &cant_rangos_rec);
    eliminar_buffer(buf);

    CU_ASSERT_TRUE_FATAL(ok);
    CU_ASSERT_EQUAL(tipo_rec, SYSCALL_TIPO_DELETE_CHECKPOINT);
    CU_ASSERT_EQUAL(ctx_rec.jid, 52);
    CU_ASSERT_EQUAL(ctx_rec.registros.pc, 3);
    CU_ASSERT_STRING_EQUAL(nombre_rec, "modelo7");
    CU_ASSERT_EQUAL(tam_rec, 0);
    CU_ASSERT_EQUAL(cant_rangos_rec, 0);
    CU_ASSERT_PTR_NULL(rangos_rec);

    free(nombre_rec);
    close(sv_planif[0]);
    close(sv_planif[1]);
}

// --- Tests para SSO-45 (Obtener TAM_PAGINA desde Placa) y SSO-46 (Interrupciones tardías) ---

static void* mock_placa_tam_pagina_server(void* arg) {
    int sock = *(int*)arg;
    while (1) {
        int cod_op = 0;
        if (recv(sock, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }
        if (cod_op == PLACA_OBTENER_TAM_PAGINA) {
            t_buffer* buf = recibir_buffer(sock);
            if (buf != NULL) eliminar_buffer(buf);
            enviar_placa_respuesta_tam_pagina(sock, 256);
            continue;
        }
    }
    return NULL;
}

static void test_sso45_obtener_tam_pagina_desde_placa(void) {
    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    pthread_t th;
    pthread_create(&th, NULL, mock_placa_tam_pagina_server, &sv[0]);

    // Valor inicial de fallback
    core_set_tam_pagina(64);
    CU_ASSERT_EQUAL(core_get_tam_pagina(), 64);

    // Consulta dinámica a Placa -> debe actualizar a 256
    CU_ASSERT_TRUE(core_solicitar_tam_pagina_placa(sv[1], test_logger));
    CU_ASSERT_EQUAL(core_get_tam_pagina(), 256);

    // Con socket inválido debe fallar sin romper el valor vigente
    CU_ASSERT_FALSE(core_solicitar_tam_pagina_placa(-1, test_logger));
    CU_ASSERT_EQUAL(core_get_tam_pagina(), 256);

    close(sv[1]);
    pthread_join(th, NULL);
    close(sv[0]);

    // Restaurar valor por defecto para el resto de tests
    core_set_tam_pagina(64);
}

static void test_sso46_drenar_interrupcion_tardia_y_validar_jid(void) {
    // 1. Drenado previo a despacho: una INTERRUPCION tardía encolada antes de un DESPACHO_JOB
    //    debe descartarse sin tocar el DESPACHO_JOB ni desalojar al nuevo Job.
    int sv_placa[2];
    int sv_planif[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_placa), 0);
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_planif), 0);

    const char* script[] = {
        "SET AX 7",
        "SUM AX 3",
        "EXIT"
    };
    t_mock_placa_args args = {
        .socket = sv_placa[0],
        .script = script,
        .lineas = sizeof(script) / sizeof(script[0])
    };
    pthread_t th_placa;
    pthread_create(&th_placa, NULL, mock_placa_server, &args);

    t_contexto_ejecucion ctx_nuevo;
    memset(&ctx_nuevo, 0, sizeof(ctx_nuevo));
    ctx_nuevo.jid = 20;
    ctx_nuevo.registros.pc = 0;

    // Encolar interrupción tardía del Job 10 seguida del despacho del Job 20
    enviar_interrupcion(sv_planif[0], 10);
    enviar_despacho_job(sv_planif[0], &ctx_nuevo);

    core_drenar_interrupciones_pendientes(sv_planif[1], test_logger);

    // El DESPACHO_JOB debe permanecer intacto en el socket
    int cod_op = 0;
    CU_ASSERT_EQUAL(recv(sv_planif[1], &cod_op, sizeof(int), MSG_WAITALL), (ssize_t)sizeof(int));
    CU_ASSERT_EQUAL(cod_op, DESPACHO_JOB);
    t_buffer* buf_desp = recibir_buffer(sv_planif[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_desp);
    t_contexto_ejecucion* ctx_rec = deserializar_contexto(buf_desp->stream);
    eliminar_buffer(buf_desp);
    CU_ASSERT_PTR_NOT_NULL_FATAL(ctx_rec);
    CU_ASSERT_EQUAL(ctx_rec->jid, 20);

    // Ejecutar Job 20: debe completar todas sus instrucciones con MOTIVO_EXIT
    t_motivo_desalojo motivo = core_ejecutar_ciclo_instruccion(ctx_rec, sv_planif[1], sv_placa[1], test_logger);
    CU_ASSERT_EQUAL(motivo, MOTIVO_EXIT);
    CU_ASSERT_EQUAL(ctx_rec->registros.ax, 10);
    CU_ASSERT_EQUAL(ctx_rec->registros.pc, 2);
    contexto_destroy(ctx_rec);

    // 2. Validación de JID en check_interrupt: una INTERRUPCION tardía de otro JID (10)
    //    que llega durante la ejecución del Job 21 debe descartarse sin interrumpir.
    t_contexto_ejecucion ctx21;
    memset(&ctx21, 0, sizeof(ctx21));
    ctx21.jid = 21;
    ctx21.registros.pc = 0;

    enviar_interrupcion(sv_planif[0], 10);
    motivo = core_ejecutar_ciclo_instruccion(&ctx21, sv_planif[1], sv_placa[1], test_logger);
    CU_ASSERT_EQUAL(motivo, MOTIVO_EXIT);
    CU_ASSERT_EQUAL(ctx21.registros.ax, 10);
    CU_ASSERT_EQUAL(ctx21.registros.pc, 2);

    // 3. Validación positiva: una INTERRUPCION cuyo JID coincide con el Job actual (22)
    //    sí debe desalojarlo con MOTIVO_QUANTUM tras la primera instrucción.
    t_contexto_ejecucion ctx22;
    memset(&ctx22, 0, sizeof(ctx22));
    ctx22.jid = 22;
    ctx22.registros.pc = 0;

    enviar_interrupcion(sv_planif[0], 22);
    motivo = core_ejecutar_ciclo_instruccion(&ctx22, sv_planif[1], sv_placa[1], test_logger);
    CU_ASSERT_EQUAL(motivo, MOTIVO_QUANTUM);
    CU_ASSERT_EQUAL(ctx22.registros.ax, 7);
    CU_ASSERT_EQUAL(ctx22.registros.pc, 1);

    close(sv_placa[1]);
    pthread_join(th_placa, NULL);
    close(sv_placa[0]);
    close(sv_planif[0]);
    close(sv_planif[1]);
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
        (NULL == CU_add_test(suite, "test_interrupcion", test_interrupcion)) ||
        (NULL == CU_add_test(suite, "test_mmu_traduccion_y_offset", test_mmu_traduccion_y_offset)) ||
        (NULL == CU_add_test(suite, "test_mmu_acceso_particionado_dos_paginas", test_mmu_acceso_particionado_dos_paginas)) ||
        (NULL == CU_add_test(suite, "test_mmu_page_fault_y_preservacion_pc", test_mmu_page_fault_y_preservacion_pc)) ||
        (NULL == CU_add_test(suite, "test_mmu_instruccion_forward_training", test_mmu_instruccion_forward_training)) ||
        (NULL == CU_add_test(suite, "test_syscall_save_checkpoint_y_desalojo", test_syscall_save_checkpoint_y_desalojo)) ||
        (NULL == CU_add_test(suite, "test_syscall_load_checkpoint_y_desalojo", test_syscall_load_checkpoint_y_desalojo)) ||
        (NULL == CU_add_test(suite, "test_syscall_delete_checkpoint_y_desalojo", test_syscall_delete_checkpoint_y_desalojo)) ||
        (NULL == CU_add_test(suite, "test_sso45_obtener_tam_pagina_desde_placa", test_sso45_obtener_tam_pagina_desde_placa)) ||
        (NULL == CU_add_test(suite, "test_sso46_drenar_interrupcion_tardia_y_validar_jid", test_sso46_drenar_interrupcion_tardia_y_validar_jid))) {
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
