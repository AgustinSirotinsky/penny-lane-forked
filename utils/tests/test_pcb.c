#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <CUnit/Basic.h>
#include <utils/pcb.h>
#include <utils/utils.h>

static void test_creacion_pcb(void) {
    uint32_t jid_test = 42;
    const char* script_path = "/home/utnso/scripts/job_entrenamiento.asm";
    double estimacion_inicial = 10000.0;

    t_pcb* pcb = pcb_create(jid_test, script_path, estimacion_inicial);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb);

    CU_ASSERT_EQUAL(pcb->jid, jid_test);
    CU_ASSERT_EQUAL(pcb->estado, ESTADO_NEW);
    CU_ASSERT_PTR_NOT_NULL(pcb->path_script);
    CU_ASSERT_STRING_EQUAL(pcb->path_script, script_path);
    CU_ASSERT_DOUBLE_EQUAL(pcb->estimacion_rafaga, estimacion_inicial, 0.0001);
    CU_ASSERT_TRUE(pcb->tiempo_creacion > 0);

    // Todos los registros deben inicializarse en 0
    CU_ASSERT_EQUAL(pcb->registros.pc, 0);
    CU_ASSERT_EQUAL(pcb->registros.p0, 0);
    CU_ASSERT_EQUAL(pcb->registros.p1, 0);
    CU_ASSERT_EQUAL(pcb->registros.p2, 0);
    CU_ASSERT_EQUAL(pcb->registros.p3, 0);
    CU_ASSERT_EQUAL(pcb->registros.p4, 0);
    CU_ASSERT_EQUAL(pcb->registros.p5, 0);
    CU_ASSERT_EQUAL(pcb->registros.ax, 0);
    CU_ASSERT_EQUAL(pcb->registros.bx, 0);
    CU_ASSERT_EQUAL(pcb->registros.cx, 0);
    CU_ASSERT_EQUAL(pcb->registros.dx, 0);
    CU_ASSERT_EQUAL(pcb->registros.e1, 0);
    CU_ASSERT_EQUAL(pcb->registros.e2, 0);
    CU_ASSERT_EQUAL(pcb->registros.e3, 0);

    // Todas las estadísticas deben inicializarse en 0
    CU_ASSERT_EQUAL(pcb->cant_syscalls, 0);
    CU_ASSERT_EQUAL(pcb->cant_page_faults, 0);
    CU_ASSERT_EQUAL(pcb->transiciones_ready_exec, 0);
    CU_ASSERT_EQUAL(pcb->max_memoria_dinamica, 0);
    CU_ASSERT_EQUAL(pcb->tiempo_fin, 0);
    CU_ASSERT_EQUAL(pcb->tiempo_espera_new_total, 0);
    CU_ASSERT_EQUAL(pcb->tiempo_espera_ready_total, 0);

    pcb_destroy(pcb);
}

static void test_copia_y_extraccion_registros(void) {
    t_pcb* pcb = pcb_create(1, "test.asm", 5000.0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb);

    // Modificar registros en PCB
    pcb->registros.pc = 15;
    pcb->registros.p0 = 1024;
    pcb->registros.p1 = 2048;
    pcb->registros.p2 = 3072;
    pcb->registros.p3 = 4096;
    pcb->registros.p4 = 5120;
    pcb->registros.p5 = 6144;
    pcb->registros.ax = 42;
    pcb->registros.bx = 84;
    pcb->registros.cx = 126;
    pcb->registros.dx = 168;
    pcb->registros.e1 = 10;
    pcb->registros.e2 = 20;
    pcb->registros.e3 = 30;

    // Extraer contexto
    t_contexto_ejecucion* ctx = pcb_extraer_contexto(pcb);
    CU_ASSERT_PTR_NOT_NULL_FATAL(ctx);
    CU_ASSERT_EQUAL(ctx->jid, 1);
    CU_ASSERT_EQUAL(ctx->registros.pc, 15);
    CU_ASSERT_EQUAL(ctx->registros.p0, 1024);
    CU_ASSERT_EQUAL(ctx->registros.p1, 2048);
    CU_ASSERT_EQUAL(ctx->registros.p2, 3072);
    CU_ASSERT_EQUAL(ctx->registros.p3, 4096);
    CU_ASSERT_EQUAL(ctx->registros.p4, 5120);
    CU_ASSERT_EQUAL(ctx->registros.p5, 6144);
    CU_ASSERT_EQUAL(ctx->registros.ax, 42);
    CU_ASSERT_EQUAL(ctx->registros.bx, 84);
    CU_ASSERT_EQUAL(ctx->registros.cx, 126);
    CU_ASSERT_EQUAL(ctx->registros.dx, 168);
    CU_ASSERT_EQUAL(ctx->registros.e1, 10);
    CU_ASSERT_EQUAL(ctx->registros.e2, 20);
    CU_ASSERT_EQUAL(ctx->registros.e3, 30);

    // Modificar contexto simulando ejecución en Core
    ctx->registros.pc = 16;
    ctx->registros.ax = 999;
    ctx->registros.e3 = 777;

    // Actualizar PCB con el contexto devuelto
    pcb_actualizar_contexto(pcb, ctx);
    CU_ASSERT_EQUAL(pcb->registros.pc, 16);
    CU_ASSERT_EQUAL(pcb->registros.ax, 999);
    CU_ASSERT_EQUAL(pcb->registros.e3, 777);

    contexto_destroy(ctx);
    pcb_destroy(pcb);
}

static void test_serializacion_deserializacion_contexto(void) {
    // Verificar tamaño binario requerido
    CU_ASSERT_EQUAL(sizeof(t_registros_core), 56);
    CU_ASSERT_EQUAL(sizeof(t_contexto_ejecucion), 60);

    t_contexto_ejecucion original;
    original.jid = 1001;
    original.registros.pc = 7;
    original.registros.p0 = 100;
    original.registros.p1 = 200;
    original.registros.p2 = 300;
    original.registros.p3 = 400;
    original.registros.p4 = 500;
    original.registros.p5 = 600;
    original.registros.ax = 0xAAAAAAAA;
    original.registros.bx = 0xBBBBBBBB;
    original.registros.cx = 0xCCCCCCCC;
    original.registros.dx = 0xDDDDDDDD;
    original.registros.e1 = 12345;
    original.registros.e2 = 67890;
    original.registros.e3 = 54321;

    uint32_t stream_size = 0;
    void* stream = serializar_contexto(&original, &stream_size);

    CU_ASSERT_PTR_NOT_NULL_FATAL(stream);
    CU_ASSERT_EQUAL(stream_size, 60);

    // Deserializar
    t_contexto_ejecucion* deserializado = deserializar_contexto(stream);
    CU_ASSERT_PTR_NOT_NULL_FATAL(deserializado);

    // Comparar campo por campo
    CU_ASSERT_EQUAL(deserializado->jid, original.jid);
    CU_ASSERT_EQUAL(deserializado->registros.pc, original.registros.pc);
    CU_ASSERT_EQUAL(deserializado->registros.p0, original.registros.p0);
    CU_ASSERT_EQUAL(deserializado->registros.p1, original.registros.p1);
    CU_ASSERT_EQUAL(deserializado->registros.p2, original.registros.p2);
    CU_ASSERT_EQUAL(deserializado->registros.p3, original.registros.p3);
    CU_ASSERT_EQUAL(deserializado->registros.p4, original.registros.p4);
    CU_ASSERT_EQUAL(deserializado->registros.p5, original.registros.p5);
    CU_ASSERT_EQUAL(deserializado->registros.ax, original.registros.ax);
    CU_ASSERT_EQUAL(deserializado->registros.bx, original.registros.bx);
    CU_ASSERT_EQUAL(deserializado->registros.cx, original.registros.cx);
    CU_ASSERT_EQUAL(deserializado->registros.dx, original.registros.dx);
    CU_ASSERT_EQUAL(deserializado->registros.e1, original.registros.e1);
    CU_ASSERT_EQUAL(deserializado->registros.e2, original.registros.e2);
    CU_ASSERT_EQUAL(deserializado->registros.e3, original.registros.e3);

    // Comparación binaria total de memoria contigua
    CU_ASSERT_EQUAL(memcmp(&original, deserializado, sizeof(t_contexto_ejecucion)), 0);

    contexto_destroy(deserializado);
    free(stream);
}

static void test_serializacion_desalojo(void) {
    t_contexto_ejecucion original;
    memset(&original, 0, sizeof(t_contexto_ejecucion));
    original.jid = 77;
    original.registros.pc = 12;
    original.registros.ax = 42;

    uint32_t stream_size = 0;
    void* stream = serializar_desalojo(&original, MOTIVO_EXIT, &stream_size);
    CU_ASSERT_PTR_NOT_NULL_FATAL(stream);
    CU_ASSERT_EQUAL(stream_size, sizeof(t_contexto_ejecucion) + sizeof(uint32_t));

    t_motivo_desalojo motivo = MOTIVO_QUANTUM;
    t_contexto_ejecucion* deserializado = deserializar_desalojo(stream, &motivo);
    CU_ASSERT_PTR_NOT_NULL_FATAL(deserializado);
    CU_ASSERT_EQUAL(motivo, MOTIVO_EXIT);
    CU_ASSERT_EQUAL(deserializado->jid, 77);
    CU_ASSERT_EQUAL(deserializado->registros.pc, 12);
    CU_ASSERT_EQUAL(deserializado->registros.ax, 42);

    contexto_destroy(deserializado);
    free(stream);
}

static void test_casos_borde_y_seguridad(void) {
    // Destrucción de punteros nulos no debe provocar crash
    pcb_destroy(NULL);
    contexto_destroy(NULL);

    // PCB con path_script NULL
    t_pcb* pcb_sin_path = pcb_create(99, NULL, 1500.0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(pcb_sin_path);
    CU_ASSERT_PTR_NULL(pcb_sin_path->path_script);
    pcb_destroy(pcb_sin_path);

    // Serialización / deserialización con NULL
    uint32_t tam = 999;
    void* null_stream = serializar_contexto(NULL, &tam);
    CU_ASSERT_PTR_NULL(null_stream);
    CU_ASSERT_EQUAL(tam, 0);

    t_contexto_ejecucion* null_ctx = deserializar_contexto(NULL);
    CU_ASSERT_PTR_NULL(null_ctx);
}

static void test_fetch_y_creacion_job(void) {
    // Probar deserializar_fetch_instruccion
    uint32_t buf_fetch[2] = { 42, 17 };
    uint32_t jid_out = 0, pc_out = 0;
    bool ok_fetch = deserializar_fetch_instruccion(buf_fetch, sizeof(buf_fetch), &jid_out, &pc_out);
    CU_ASSERT_TRUE(ok_fetch);
    CU_ASSERT_EQUAL(jid_out, 42);
    CU_ASSERT_EQUAL(pc_out, 17);

    // Casos borde fetch
    CU_ASSERT_FALSE(deserializar_fetch_instruccion(NULL, sizeof(buf_fetch), &jid_out, &pc_out));
    CU_ASSERT_FALSE(deserializar_fetch_instruccion(buf_fetch, sizeof(uint32_t), &jid_out, &pc_out));

    // Probar deserializar_creacion_job
    const char* script_path = "scripts/test_job.asm";
    uint32_t path_len = strlen(script_path) + 1;
    char buffer_creacion[128];
    uint32_t jid_creacion = 7;
    memcpy(buffer_creacion, &jid_creacion, sizeof(uint32_t));
    memcpy(buffer_creacion + sizeof(uint32_t), &path_len, sizeof(uint32_t));
    memcpy(buffer_creacion + 2 * sizeof(uint32_t), script_path, path_len);

    uint32_t jid_res = 0;
    char* path_res = NULL;
    bool ok_creacion = deserializar_creacion_job(buffer_creacion, sizeof(uint32_t)*2 + path_len, &jid_res, &path_res);
    CU_ASSERT_TRUE(ok_creacion);
    CU_ASSERT_EQUAL(jid_res, 7);
    CU_ASSERT_PTR_NOT_NULL_FATAL(path_res);
    CU_ASSERT_STRING_EQUAL(path_res, script_path);
    free(path_res);
}

static void test_protocolo_placa(void) {
    // 1. Primitivas
    t_buffer buf = { .size = 0, .stream = NULL };
    buffer_empaquetar_uint32(&buf, 12345);
    buffer_empaquetar_int32(&buf, -9876);
    buffer_empaquetar_string(&buf, "Hola Placa");
    const char bin_data[] = { 0xDE, 0xAD, 0xBE, 0xEF };
    buffer_empaquetar_bytes(&buf, bin_data, sizeof(bin_data));

    uint32_t offset = 0;
    uint32_t u32_res = 0;
    int32_t i32_res = 0;
    char* str_res = NULL;
    char bin_res[4];

    CU_ASSERT_TRUE(buffer_desempaquetar_uint32(buf.stream, buf.size, &offset, &u32_res));
    CU_ASSERT_EQUAL(u32_res, 12345);
    CU_ASSERT_TRUE(buffer_desempaquetar_int32(buf.stream, buf.size, &offset, &i32_res));
    CU_ASSERT_EQUAL(i32_res, -9876);
    CU_ASSERT_TRUE(buffer_desempaquetar_string(buf.stream, buf.size, &offset, &str_res));
    CU_ASSERT_PTR_NOT_NULL_FATAL(str_res);
    CU_ASSERT_STRING_EQUAL(str_res, "Hola Placa");
    free(str_res);
    CU_ASSERT_TRUE(buffer_desempaquetar_bytes(buf.stream, buf.size, &offset, bin_res, 4));
    CU_ASSERT_EQUAL(memcmp(bin_res, bin_data, 4), 0);
    free(buf.stream);

    // 2. PLACA_ASIGNAR_ESPACIO (formato directo)
    uint32_t jid_asig = 10, tam_asig = 256;
    char raw_asig[8];
    memcpy(raw_asig, &jid_asig, 4);
    memcpy(raw_asig + 4, &tam_asig, 4);
    uint32_t out_jid = 0, out_tam = 0;
    CU_ASSERT_TRUE(deserializar_placa_asignar_espacio(raw_asig, 8, &out_jid, &out_tam));
    CU_ASSERT_EQUAL(out_jid, 10);
    CU_ASSERT_EQUAL(out_tam, 256);

    // 3. PLACA_ASIGNAR_ESPACIO (formato agregar_a_paquete)
    t_paquete* paq_asig = crear_paquete();
    paq_asig->codigo_operacion = PLACA_ASIGNAR_ESPACIO;
    agregar_a_paquete(paq_asig, &jid_asig, sizeof(uint32_t));
    agregar_a_paquete(paq_asig, &tam_asig, sizeof(uint32_t));
    out_jid = 0; out_tam = 0;
    CU_ASSERT_TRUE(deserializar_placa_asignar_espacio(paq_asig->buffer->stream, paq_asig->buffer->size, &out_jid, &out_tam));
    CU_ASSERT_EQUAL(out_jid, 10);
    CU_ASSERT_EQUAL(out_tam, 256);
    eliminar_paquete(paq_asig);

    // 4. PLACA_OBTENER_MARCO
    uint32_t jid_om = 5, pag_om = 3;
    t_paquete* paq_om = crear_paquete();
    paq_om->codigo_operacion = PLACA_OBTENER_MARCO;
    agregar_a_paquete(paq_om, &jid_om, sizeof(uint32_t));
    agregar_a_paquete(paq_om, &pag_om, sizeof(uint32_t));
    uint32_t out_jom = 0, out_pom = 0;
    CU_ASSERT_TRUE(deserializar_placa_obtener_marco(paq_om->buffer->stream, paq_om->buffer->size, &out_jom, &out_pom));
    CU_ASSERT_EQUAL(out_jom, 5);
    CU_ASSERT_EQUAL(out_pom, 3);
    eliminar_paquete(paq_om);

    // 5. PLACA_CARGA_PAGINA
    t_paquete* paq_cp = crear_paquete();
    paq_cp->codigo_operacion = PLACA_CARGA_PAGINA;
    agregar_a_paquete(paq_cp, &jid_om, sizeof(uint32_t));
    agregar_a_paquete(paq_cp, &pag_om, sizeof(uint32_t));
    uint32_t out_jcp = 0, out_pcp = 0;
    CU_ASSERT_TRUE(deserializar_placa_carga_pagina(paq_cp->buffer->stream, paq_cp->buffer->size, &out_jcp, &out_pcp));
    CU_ASSERT_EQUAL(out_jcp, 5);
    CU_ASSERT_EQUAL(out_pcp, 3);
    eliminar_paquete(paq_cp);

    // 6. PLACA_DESLOCKEO_PAGINAS y PLACA_FINALIZAR_JOB
    uint32_t jid_dl = 42;
    t_paquete* paq_dl = crear_paquete();
    paq_dl->codigo_operacion = PLACA_DESLOCKEO_PAGINAS;
    agregar_a_paquete(paq_dl, &jid_dl, sizeof(uint32_t));
    uint32_t out_jdl = 0;
    CU_ASSERT_TRUE(deserializar_placa_deslockeo_paginas(paq_dl->buffer->stream, paq_dl->buffer->size, &out_jdl));
    CU_ASSERT_EQUAL(out_jdl, 42);
    eliminar_paquete(paq_dl);

    t_paquete* paq_fj = crear_paquete();
    paq_fj->codigo_operacion = PLACA_FINALIZAR_JOB;
    agregar_a_paquete(paq_fj, &jid_dl, sizeof(uint32_t));
    uint32_t out_jfj = 0;
    CU_ASSERT_TRUE(deserializar_placa_finalizar_job(paq_fj->buffer->stream, paq_fj->buffer->size, &out_jfj));
    CU_ASSERT_EQUAL(out_jfj, 42);
    eliminar_paquete(paq_fj);

    // 7. PLACA_ESCRIBIR_MEMORIA
    const char data_wr[] = "TestData1234";
    uint32_t tam_wr = sizeof(data_wr);
    uint32_t df_wr = 128;
    t_paquete* paq_wr = crear_paquete();
    paq_wr->codigo_operacion = PLACA_ESCRIBIR_MEMORIA;
    agregar_a_paquete(paq_wr, &jid_dl, sizeof(uint32_t));
    agregar_a_paquete(paq_wr, &df_wr, sizeof(uint32_t));
    agregar_a_paquete(paq_wr, &tam_wr, sizeof(uint32_t));
    agregar_a_paquete(paq_wr, (void*)data_wr, tam_wr);

    uint32_t out_jwr = 0, out_dfwr = 0, out_tamwr = 0;
    void* out_byteswr = NULL;
    CU_ASSERT_TRUE(deserializar_placa_escribir_memoria(paq_wr->buffer->stream, paq_wr->buffer->size,
                                                       &out_jwr, &out_dfwr, &out_tamwr, &out_byteswr));
    CU_ASSERT_EQUAL(out_jwr, 42);
    CU_ASSERT_EQUAL(out_dfwr, 128);
    CU_ASSERT_EQUAL(out_tamwr, tam_wr);
    CU_ASSERT_PTR_NOT_NULL_FATAL(out_byteswr);
    CU_ASSERT_EQUAL(memcmp(out_byteswr, data_wr, tam_wr), 0);
    free(out_byteswr);
    eliminar_paquete(paq_wr);
}

int main(void) {
    if (CUE_SUCCESS != CU_initialize_registry()) {
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_PCB_y_Contexto", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_creacion_pcb", test_creacion_pcb)) ||
        (NULL == CU_add_test(suite, "test_copia_y_extraccion_registros", test_copia_y_extraccion_registros)) ||
        (NULL == CU_add_test(suite, "test_serializacion_deserializacion_contexto", test_serializacion_deserializacion_contexto)) ||
        (NULL == CU_add_test(suite, "test_serializacion_desalojo", test_serializacion_desalojo)) ||
        (NULL == CU_add_test(suite, "test_casos_borde_y_seguridad", test_casos_borde_y_seguridad)) ||
        (NULL == CU_add_test(suite, "test_fetch_y_creacion_job", test_fetch_y_creacion_job)) ||
        (NULL == CU_add_test(suite, "test_protocolo_placa", test_protocolo_placa))) {
        CU_cleanup_registry();
        return CU_get_error();
    }

    CU_basic_set_mode(CU_BRM_VERBOSE);
    CU_basic_run_tests();

    unsigned int fails = CU_get_number_of_failures();
    CU_cleanup_registry();

    return (fails == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
