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

static void test_memoria_usuario_estructuras_base(void) {
    bool ok = memoria_usuario_inicializar(4096, 64);
    CU_ASSERT_TRUE(ok);
    CU_ASSERT_TRUE(memoria_usuario_esta_inicializada());

    CU_ASSERT_EQUAL(memoria_marcos_totales(), 64);
    CU_ASSERT_EQUAL(memoria_marcos_libres(), 64);
    CU_ASSERT_EQUAL(memoria_marcos_ocupados(), 0);
    CU_ASSERT_EQUAL(memoria_marcos_lockeados(), 0);
    CU_ASSERT_EQUAL(memoria_cantidad_jobs(), 0);

    CU_ASSERT_TRUE(memoria_registrar_job(1));
    CU_ASSERT_EQUAL(memoria_cantidad_jobs(), 1);

    t_entrada_pagina* p0 = memoria_agregar_pagina(1, 100);
    CU_ASSERT_PTR_NOT_NULL_FATAL(p0);
    CU_ASSERT_EQUAL(p0->nro_pagina, 0);
    CU_ASSERT_FALSE(p0->presente);
    CU_ASSERT_EQUAL(p0->nro_marco, -1);
    CU_ASSERT_EQUAL(p0->slot_offload, 100);

    t_entrada_pagina* p1 = memoria_agregar_pagina(1, 101);
    CU_ASSERT_PTR_NOT_NULL_FATAL(p1);
    CU_ASSERT_EQUAL(p1->nro_pagina, 1);
    CU_ASSERT_FALSE(p1->presente);
    CU_ASSERT_EQUAL(p1->nro_marco, -1);
    CU_ASSERT_EQUAL(p1->slot_offload, 101);

    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(1), 2);
    CU_ASSERT_EQUAL(memoria_paginas_residentes_job(1), 0);

    t_entrada_pagina* p_get0 = memoria_obtener_entrada_pagina(1, 0);
    CU_ASSERT_PTR_EQUAL(p_get0, p0);
    t_entrada_pagina* p_get1 = memoria_obtener_entrada_pagina(1, 1);
    CU_ASSERT_PTR_EQUAL(p_get1, p1);
    t_entrada_pagina* p_get2 = memoria_obtener_entrada_pagina(1, 2);
    CU_ASSERT_PTR_NULL(p_get2);

    void* ptr_m0 = memoria_obtener_puntero_marco(0);
    CU_ASSERT_PTR_NOT_NULL(ptr_m0);
    void* ptr_m63 = memoria_obtener_puntero_marco(63);
    CU_ASSERT_PTR_NOT_NULL(ptr_m63);
    void* ptr_m64 = memoria_obtener_puntero_marco(64);
    CU_ASSERT_PTR_NULL(ptr_m64);

    memoria_usuario_destruir();
    CU_ASSERT_FALSE(memoria_usuario_esta_inicializada());
}

static void test_memoria_usuario_locking_y_deslockeo(void) {
    CU_ASSERT_TRUE(memoria_usuario_inicializar(4096, 64));

    CU_ASSERT_TRUE(memoria_registrar_job(10));
    t_entrada_pagina* p0 = memoria_agregar_pagina(10, 50);
    CU_ASSERT_PTR_NOT_NULL_FATAL(p0);

    // Simular que la página 0 se cargó en el marco 5 y se lockeó por traducción MMU
    p0->presente = true;
    p0->nro_marco = 5;
    p0->locked = true;
    t_marco* m5 = memoria_obtener_marco(5);
    CU_ASSERT_PTR_NOT_NULL_FATAL(m5);
    m5->libre = false;
    m5->locked = true;
    m5->jid_duenio = 10;
    m5->nro_pagina = 0;

    CU_ASSERT_EQUAL(memoria_marcos_lockeados(), 1);
    CU_ASSERT_EQUAL(memoria_marcos_ocupados(), 1);
    CU_ASSERT_EQUAL(memoria_marcos_libres(), 63);
    CU_ASSERT_EQUAL(memoria_paginas_residentes_job(10), 1);

    // Deslockear páginas del Job 10
    memoria_deslockear_paginas_job(10);

    CU_ASSERT_FALSE(p0->locked);
    CU_ASSERT_FALSE(m5->locked);
    CU_ASSERT_EQUAL(memoria_marcos_lockeados(), 0);
    CU_ASSERT_EQUAL(memoria_marcos_ocupados(), 1);
    CU_ASSERT_EQUAL(memoria_marcos_libres(), 63);

    memoria_usuario_destruir();
}

static void test_memoria_usuario_finalizar_job(void) {
    CU_ASSERT_TRUE(memoria_usuario_inicializar(4096, 64));

    CU_ASSERT_TRUE(memoria_registrar_job(20));
    t_entrada_pagina* p0 = memoria_agregar_pagina(20, 10);
    t_entrada_pagina* p1 = memoria_agregar_pagina(20, 11);
    (void)memoria_agregar_pagina(20, 12); // p2 en offload

    // Mapear p0 a marco 2 y p1 a marco 4
    p0->presente = true;
    p0->nro_marco = 2;
    t_marco* m2 = memoria_obtener_marco(2);
    m2->libre = false;
    m2->jid_duenio = 20;
    m2->nro_pagina = 0;

    p1->presente = true;
    p1->nro_marco = 4;
    t_marco* m4 = memoria_obtener_marco(4);
    m4->libre = false;
    m4->jid_duenio = 20;
    m4->nro_pagina = 1;

    CU_ASSERT_EQUAL(memoria_marcos_libres(), 62);
    CU_ASSERT_EQUAL(memoria_cantidad_jobs(), 1);

    // Finalizar Job 20
    memoria_finalizar_job(20);

    CU_ASSERT_EQUAL(memoria_marcos_libres(), 64);
    CU_ASSERT_TRUE(m2->libre);
    CU_ASSERT_TRUE(m4->libre);
    CU_ASSERT_EQUAL(memoria_cantidad_jobs(), 0);
    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(20), 0);

    memoria_usuario_destruir();
}

static void test_offload_inicializacion_y_escritura_lectura(void) {
    const char* path_off = "/tmp/test_offload_unit.dat";
    unlink(path_off);

    bool ok = offload_inicializar(path_off, 256, 64, 0);
    CU_ASSERT_TRUE(ok);
    CU_ASSERT_TRUE(offload_esta_inicializado());

    CU_ASSERT_EQUAL(offload_slots_totales(), 4);
    CU_ASSERT_EQUAL(offload_slots_libres(), 4);
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 0);
    CU_ASSERT_EQUAL(offload_tam_total(), 256);

    // Verificar tamaño real del archivo en disco
    struct stat st;
    CU_ASSERT_EQUAL(stat(path_off, &st), 0);
    CU_ASSERT_EQUAL(st.st_size, 256);

    // Escritura y lectura en slot 1
    char buf_escritura[64];
    memset(buf_escritura, 'A', sizeof(buf_escritura));
    CU_ASSERT_TRUE(offload_escribir_pagina(1, buf_escritura));

    char buf_lectura[64];
    memset(buf_lectura, 0, sizeof(buf_lectura));
    CU_ASSERT_TRUE(offload_leer_pagina(1, buf_lectura));
    CU_ASSERT_EQUAL(memcmp(buf_escritura, buf_lectura, 64), 0);

    // Reserva manual de slots
    int32_t s0 = offload_reservar_slot();
    CU_ASSERT_EQUAL(s0, 0);
    CU_ASSERT_EQUAL(offload_slots_libres(), 3);
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 1);

    offload_liberar_slot(0);
    CU_ASSERT_EQUAL(offload_slots_libres(), 4);

    offload_destruir();
    CU_ASSERT_FALSE(offload_esta_inicializado());
    unlink(path_off);
}

static void test_memoria_alloc_exitosa_y_fallo_espacio(void) {
    const char* path_off = "/tmp/test_offload_alloc.dat";
    unlink(path_off);

    CU_ASSERT_TRUE(offload_inicializar(path_off, 256, 64, 0)); // 4 slots totales
    CU_ASSERT_TRUE(memoria_usuario_inicializar(256, 64));      // 4 marcos totales

    CU_ASSERT_TRUE(memoria_registrar_job(1));

    // ALLOC 1: 100 bytes -> 2 páginas lógicas (slots 0 y 1). dir_logica inicial = 0.
    uint32_t dir1 = memoria_asignar_espacio(1, 100);
    CU_ASSERT_EQUAL(dir1, 0);
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 2);
    CU_ASSERT_EQUAL(offload_slots_libres(), 2);
    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(1), 2);

    // ALLOC 2: 64 bytes -> 1 página lógica (slot 2). dir_logica inicial = 2 * 64 = 128.
    uint32_t dir2 = memoria_asignar_espacio(1, 64);
    CU_ASSERT_EQUAL(dir2, 128);
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 3);
    CU_ASSERT_EQUAL(offload_slots_libres(), 1);
    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(1), 3);

    // ALLOC 3: 128 bytes -> requiere 2 páginas, pero solo queda 1 slot libre en Offload.
    // Debe fallar y retornar UINT32_MAX.
    uint32_t dir_fallo = memoria_asignar_espacio(1, 128);
    CU_ASSERT_EQUAL(dir_fallo, UINT32_MAX);
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 3);
    CU_ASSERT_EQUAL(offload_slots_libres(), 1);
    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(1), 3);

    // ALLOC 4: 64 bytes -> 1 página. Queda exactamente 1 slot libre. Debe tener éxito.
    uint32_t dir3 = memoria_asignar_espacio(1, 64);
    CU_ASSERT_EQUAL(dir3, 192); // Página 3 * 64 = 192
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 4);
    CU_ASSERT_EQUAL(offload_slots_libres(), 0);
    CU_ASSERT_EQUAL(memoria_cantidad_paginas_job(1), 4);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_memoria_free_liberacion_correcta(void) {
    const char* path_off = "/tmp/test_offload_free.dat";
    unlink(path_off);

    CU_ASSERT_TRUE(offload_inicializar(path_off, 256, 64, 0)); // 4 slots
    CU_ASSERT_TRUE(memoria_usuario_inicializar(256, 64));      // 4 marcos

    CU_ASSERT_TRUE(memoria_registrar_job(5));

    // ALLOC: 128 bytes (2 páginas, dir_logica 0)
    uint32_t dir0 = memoria_asignar_espacio(5, 128);
    CU_ASSERT_EQUAL(dir0, 0);

    // ALLOC: 64 bytes (1 página, dir_logica 128)
    uint32_t dir1 = memoria_asignar_espacio(5, 64);
    CU_ASSERT_EQUAL(dir1, 128);

    CU_ASSERT_EQUAL(offload_slots_ocupados(), 3);

    // Simular que la página 0 se encuentra residente en marco 1
    t_entrada_pagina* p0 = memoria_obtener_entrada_pagina(5, 0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(p0);
    p0->presente = true;
    p0->nro_marco = 1;
    t_marco* m1 = memoria_obtener_marco(1);
    m1->libre = false;
    m1->jid_duenio = 5;
    m1->nro_pagina = 0;

    CU_ASSERT_EQUAL(memoria_marcos_libres(), 3);

    // Liberación inválida: dirección no alineada
    CU_ASSERT_FALSE(memoria_liberar_espacio(5, 10));

    // Liberación inválida: dirección que no corresponde al inicio de una asignación
    CU_ASSERT_FALSE(memoria_liberar_espacio(5, 64));

    // Liberación exitosa de dir_logica 0 (libera 2 páginas: marco 1 y slots 0 y 1 de Offload)
    CU_ASSERT_TRUE(memoria_liberar_espacio(5, 0));

    // El marco 1 debe quedar libre y limpio
    CU_ASSERT_TRUE(m1->libre);
    CU_ASSERT_EQUAL(memoria_marcos_libres(), 4);

    // Los 2 slots de Offload deben quedar liberados (quedando solo el de la segunda asignación)
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 1);
    CU_ASSERT_EQUAL(offload_slots_libres(), 3);

    // Liberar la segunda asignación
    CU_ASSERT_TRUE(memoria_liberar_espacio(5, 128));
    CU_ASSERT_EQUAL(offload_slots_ocupados(), 0);
    CU_ASSERT_EQUAL(offload_slots_libres(), 4);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_placa_socket_alloc_y_free(void) {
    const char* path_off = "/tmp/test_offload_sock.dat";
    unlink(path_off);

    CU_ASSERT_TRUE(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE(memoria_usuario_inicializar(1024, 64));

    CU_ASSERT_TRUE(memoria_registrar_job(42));

    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
    cliente->socket = sv[0];
    cliente->modulo = CORE;
    strcpy(cliente->nombre, "CORE_ALLOC_TEST");

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, cliente);

    // 1. Enviar PLACA_ASIGNAR_ESPACIO (JID 42, tamaño 128)
    enviar_placa_asignar_espacio(sv[1], 42, 128);

    int cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_ASIGNAR);
    t_buffer* buf_asig = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_asig);
    uint32_t dir_res = UINT32_MAX;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_asignar(buf_asig->stream, buf_asig->size, &dir_res));
    CU_ASSERT_EQUAL(dir_res, 0);
    eliminar_buffer(buf_asig);

    // 2. Enviar PLACA_LIBERAR_ESPACIO (JID 42, dir_logica 0)
    enviar_placa_liberar_espacio(sv[1], 42, 0);

    cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_LIBERAR);
    t_buffer* buf_lib = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_lib);
    int32_t status_lib = OPERACION_ERROR;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_liberar(buf_lib->stream, buf_lib->size, &status_lib));
    CU_ASSERT_EQUAL(status_lib, OPERACION_OK);
    eliminar_buffer(buf_lib);

    close(sv[1]);
    pthread_join(hilo_cliente, NULL);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_memoria_mmu_obtener_marco_y_page_fault(void) {
    const char* path_off = "/tmp/test_mmu_pf.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64)); // 4 marcos

    CU_ASSERT_TRUE(memoria_registrar_job(1));
    uint32_t dir = memoria_asignar_espacio(1, 128); // 2 páginas: 0 y 1
    CU_ASSERT_EQUAL(dir, 0);

    // 1. Obtener marco de página 0 aún no cargada -> Page Fault (-1)
    int32_t marco_pf = memoria_obtener_marco_mmu(1, 0);
    CU_ASSERT_EQUAL(marco_pf, -1);

    // 2. Cargar página 0 a memoria
    bool cargada = memoria_cargar_pagina(1, 0);
    CU_ASSERT_TRUE(cargada);

    // 3. Obtener marco ahora que está presente -> Debe devolver marco 0 y lockearlo
    int32_t marco_ok = memoria_obtener_marco_mmu(1, 0);
    CU_ASSERT_EQUAL(marco_ok, 0);

    t_entrada_pagina* entrada0 = memoria_obtener_entrada_pagina(1, 0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(entrada0);
    CU_ASSERT_TRUE(entrada0->locked);
    CU_ASSERT_TRUE(entrada0->uso);

    t_marco* m0 = memoria_obtener_marco(0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(m0);
    CU_ASSERT_TRUE(m0->locked);

    // 4. Deslockeo de páginas del Job
    memoria_deslockear_paginas_job(1);
    CU_ASSERT_FALSE(entrada0->locked);
    CU_ASSERT_FALSE(m0->locked);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_memoria_reemplazo_lru(void) {
    const char* path_off = "/tmp/test_lru.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(128, 64)); // 2 marcos: 0 y 1
    memoria_usuario_set_algoritmo_reemplazo("LRU");

    CU_ASSERT_TRUE(memoria_registrar_job(1));
    uint32_t dir = memoria_asignar_espacio(1, 192); // 3 páginas: 0, 1, 2
    CU_ASSERT_EQUAL(dir, 0);

    // Cargar pág 0 -> Marco 0
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 0));
    // Cargar pág 1 -> Marco 1
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 1));

    t_entrada_pagina* e0 = memoria_obtener_entrada_pagina(1, 0);
    t_entrada_pagina* e1 = memoria_obtener_entrada_pagina(1, 1);
    t_entrada_pagina* e2 = memoria_obtener_entrada_pagina(1, 2);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e1);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e2);

    CU_ASSERT_TRUE(e0->presente && e0->nro_marco == 0);
    CU_ASSERT_TRUE(e1->presente && e1->nro_marco == 1);
    CU_ASSERT_FALSE(e2->presente);

    // Esperar un breve instante y acceder a pág 0 via MMU para renovar su timestamp
    usleep(5000);
    int32_t m_acc = memoria_obtener_marco_mmu(1, 0);
    CU_ASSERT_EQUAL(m_acc, 0);

    // Deslockear para que ambas páginas sean candidatas a reemplazo
    memoria_deslockear_paginas_job(1);

    // Marco 1 (pág 1) tiene el timestamp más antiguo.
    // Cargar pág 2 debe expulsar pág 1 del Marco 1
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 2));

    CU_ASSERT_TRUE(e0->presente && e0->nro_marco == 0);
    CU_ASSERT_FALSE(e1->presente && e1->nro_marco == -1);
    CU_ASSERT_TRUE(e2->presente && e2->nro_marco == 1);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_memoria_reemplazo_clock_m(void) {
    const char* path_off = "/tmp/test_clockm.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(128, 64)); // 2 marcos: 0 y 1
    memoria_usuario_set_algoritmo_reemplazo("CLOCK-M");

    CU_ASSERT_TRUE(memoria_registrar_job(1));
    uint32_t dir = memoria_asignar_espacio(1, 192); // 3 páginas: 0, 1, 2
    CU_ASSERT_EQUAL(dir, 0);

    // Cargar pág 0 -> Marco 0
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 0));
    // Cargar pág 1 -> Marco 1
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 1));

    t_entrada_pagina* e0 = memoria_obtener_entrada_pagina(1, 0);
    t_entrada_pagina* e1 = memoria_obtener_entrada_pagina(1, 1);
    t_entrada_pagina* e2 = memoria_obtener_entrada_pagina(1, 2);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e1);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e2);

    // Marco 0: (U=1, M=0). Marco 1: (U=1, M=1).
    e0->uso = true;
    e0->modificado = false;
    e1->uso = true;
    e1->modificado = true;

    memoria_deslockear_paginas_job(1);
    memoria_set_puntero_clock(0);

    // Cargar pág 2:
    // Vuelta 1 Paso 1: ninguno es (0,0).
    // Vuelta 1 Paso 2: evalúa M0 con U=1 -> pone U=0; evalúa M1 con U=1 -> pone U=0.
    // Vuelta 2 Paso 1: M0 tiene (0,0) -> seleccionado como víctima! Puntero avanza a 1.
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 2));

    CU_ASSERT_FALSE(e0->presente && e0->nro_marco == -1);
    CU_ASSERT_TRUE(e2->presente && e2->nro_marco == 0);
    CU_ASSERT_EQUAL(memoria_obtener_puntero_clock(), 1);

    // Test de bajada al Offload por modificación de víctima:
    // Modificar el contenido de la pág 2 en Marco 0
    void* ptr_m0 = memoria_obtener_puntero_marco(0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(ptr_m0);
    strcpy((char*)ptr_m0, "DATOS_MODIFICADOS_SWAP");
    e2->modificado = true;
    uint32_t slot_e2 = e2->slot_offload;

    memoria_deslockear_paginas_job(1);

    // Con puntero en 1:
    // Marco 1 tiene e1 con (U=0, M=1).
    // Marco 0 tiene e2 con (U=1, M=1).
    // Paso 1 (desde 1): M1 no es (0,0), M0 no es (0,0).
    // Paso 2 (desde 1): M1 es (0,1) -> MATCH! Victima Marco 1.
    // Cargar pág 0 reemplaza Marco 1. Puntero avanza a 0.
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 0));
    CU_ASSERT_TRUE(e0->presente && e0->nro_marco == 1);
    CU_ASSERT_FALSE(e1->presente);
    CU_ASSERT_EQUAL(memoria_obtener_puntero_clock(), 0);

    // Ahora Marco 0 tiene e2 (U=1, M=1), Marco 1 tiene e0 (U=1, M=0).
    // Queremos expulsar Marco 0 (e2 con datos modificados).
    // Ponemos e2 con (U=0, M=1) y e0 con (U=1, M=1).
    e2->uso = false;
    e2->modificado = true;
    e0->uso = true;
    e0->modificado = true;
    memoria_set_puntero_clock(0);
    memoria_deslockear_paginas_job(1);

    // Cargar pág 1:
    // Paso 1 (desde 0): M0 es (0,1) -> no. M1 es (1,1) -> no.
    // Paso 2 (desde 0): M0 es (0,1) -> MATCH! Victima Marco 0 (e2).
    // Al ser modificado, debe bajarse al Offload en slot_e2.
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 1));
    CU_ASSERT_FALSE(e2->presente);
    CU_ASSERT_TRUE(e1->presente && e1->nro_marco == 0);

    // Verificar en Offload que se escribió "DATOS_MODIFICADOS_SWAP"
    char buf_verif[64] = {0};
    CU_ASSERT_TRUE(offload_leer_pagina(slot_e2, buf_verif));
    CU_ASSERT_STRING_EQUAL(buf_verif, "DATOS_MODIFICADOS_SWAP");

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_placa_socket_obtener_marco_y_cargar_pagina(void) {
    const char* path_off = "/tmp/test_sock_mmu.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64));

    CU_ASSERT_TRUE(memoria_registrar_job(77));
    CU_ASSERT_EQUAL(memoria_asignar_espacio(77, 64), 0); // Pág 0

    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
    cliente->socket = sv[0];
    cliente->modulo = CORE;
    strcpy(cliente->nombre, "CORE_MMU_TEST");

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, cliente);

    // 1. Core solicita marco de pág 0 -> Debe devolver -1 (Page Fault)
    enviar_placa_obtener_marco(sv[1], 77, 0);

    int cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_MARCO);
    t_buffer* buf_marco = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_marco);
    int32_t marco_res = 999;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_marco(buf_marco->stream, buf_marco->size, &marco_res));
    CU_ASSERT_EQUAL(marco_res, -1);
    eliminar_buffer(buf_marco);

    // 2. Planificador solicita carga de pág 0
    enviar_placa_carga_pagina(sv[1], 77, 0);

    cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_CARGA);
    t_buffer* buf_carga = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_carga);
    int32_t status_carga = OPERACION_ERROR;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_carga(buf_carga->stream, buf_carga->size, &status_carga));
    CU_ASSERT_EQUAL(status_carga, OPERACION_OK);
    eliminar_buffer(buf_carga);

    // 3. Core vuelve a solicitar marco de pág 0 -> Debe devolver 0
    enviar_placa_obtener_marco(sv[1], 77, 0);

    cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_MARCO);
    buf_marco = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_marco);
    marco_res = -1;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_marco(buf_marco->stream, buf_marco->size, &marco_res));
    CU_ASSERT_EQUAL(marco_res, 0);
    eliminar_buffer(buf_marco);

    close(sv[1]);
    pthread_join(hilo_cliente, NULL);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_memoria_lectura_y_escritura_fisica(void) {
    const char* path_off = "/tmp/test_rw.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64)); // 4 marcos de 64 bytes
    memoria_usuario_set_retardo_memoria(0); // 0 ms para tests rápidos

    CU_ASSERT_TRUE(memoria_registrar_job(1));
    CU_ASSERT_EQUAL(memoria_asignar_espacio(1, 128), 0); // 2 páginas: 0 y 1

    // Cargar pág 0 a Marco 0
    CU_ASSERT_TRUE(memoria_cargar_pagina(1, 0));

    t_entrada_pagina* e0 = memoria_obtener_entrada_pagina(1, 0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
    CU_ASSERT_FALSE(e0->modificado);

    // 1. Escritura física de datos en dirección 0
    const char* texto = "HOLA_SISTEMAS_OPERATIVOS";
    uint32_t len_texto = strlen(texto) + 1;
    CU_ASSERT_TRUE(memoria_escribir_fisica(1, 0, len_texto, texto));

    // Verificar que e0 se marcó como modificado y usado
    CU_ASSERT_TRUE(e0->modificado);
    CU_ASSERT_TRUE(e0->uso);

    // 2. Lectura física de datos desde dirección 0
    char buf_lectura[64] = {0};
    CU_ASSERT_TRUE(memoria_leer_fisica(1, 0, len_texto, buf_lectura));
    CU_ASSERT_STRING_EQUAL(buf_lectura, texto);

    // 3. Escritura y lectura con desplazamiento dentro del marco
    const char* subtexto = "OFFSET_DATA";
    uint32_t len_sub = strlen(subtexto) + 1;
    CU_ASSERT_TRUE(memoria_escribir_fisica(1, 32, len_sub, subtexto));

    char buf_sub[64] = {0};
    CU_ASSERT_TRUE(memoria_leer_fisica(1, 32, len_sub, buf_sub));
    CU_ASSERT_STRING_EQUAL(buf_sub, subtexto);

    // 4. Validar rechazo de accesos fuera de rango o con overflow
    char buf_invalido[16] = {0};
    // dir_fisica + tamanio > 256
    CU_ASSERT_FALSE(memoria_leer_fisica(1, 250, 10, buf_invalido));
    CU_ASSERT_FALSE(memoria_escribir_fisica(1, 250, 10, buf_invalido));
    // dir_fisica >= 256
    CU_ASSERT_FALSE(memoria_leer_fisica(1, 256, 1, buf_invalido));
    CU_ASSERT_FALSE(memoria_escribir_fisica(1, 256, 1, buf_invalido));
    // overflow
    CU_ASSERT_FALSE(memoria_leer_fisica(1, UINT32_MAX - 5, 10, buf_invalido));
    CU_ASSERT_FALSE(memoria_escribir_fisica(1, UINT32_MAX - 5, 10, buf_invalido));

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static int contar_ocurrencias(const char* texto, const char* patron) {
    int n = 0;
    const char* p = texto;
    while ((p = strstr(p, patron)) != NULL) { n++; p += strlen(patron); }
    return n;
}

static void test_memoria_log_obligatorio_lectura_escritura(void) {
    const char* path_off = "/tmp/test_log_rw.dat";
    const char* path_log = "test_placa_sso41.log";
    unlink(path_off);
    unlink(path_log);

    t_log* logger_original = placa_logger;
    placa_logger = log_create((char*)path_log, "TEST_SSO41", 0, LOG_LEVEL_INFO);
    CU_ASSERT_PTR_NOT_NULL_FATAL(placa_logger);

    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64));
    memoria_usuario_set_retardo_memoria(0);
    CU_ASSERT_TRUE(memoria_registrar_job(7));
    CU_ASSERT_EQUAL(memoria_asignar_espacio(7, 64), 0);
    CU_ASSERT_TRUE(memoria_cargar_pagina(7, 0));

    // Limpiar log previo (Subida a Memoria, etc.)
    log_destroy(placa_logger);
    unlink(path_log);
    placa_logger = log_create((char*)path_log, "TEST_SSO41", 0, LOG_LEVEL_INFO);

    const char datos[10] = "ABCDEFGHI";
    char buf[16] = {0};
    CU_ASSERT_TRUE(memoria_escribir_fisica(7, 16, 10, datos));
    CU_ASSERT_TRUE(memoria_leer_fisica(7, 16, 10, buf));
    CU_ASSERT_STRING_EQUAL(buf, datos);
    CU_ASSERT_TRUE(memoria_escribir_fisica(7, 20, 0, NULL));
    CU_ASSERT_TRUE(memoria_leer_fisica(7, 20, 0, NULL));

    log_destroy(placa_logger);
    placa_logger = logger_original;

    FILE* f = fopen(path_log, "r");
    CU_ASSERT_PTR_NOT_NULL_FATAL(f);
    char contenido[4096] = {0};
    size_t leidos = fread(contenido, 1, sizeof(contenido) - 1, f);
    fclose(f);
    CU_ASSERT_TRUE(leidos > 0);

    CU_ASSERT_EQUAL(contar_ocurrencias(contenido,
        "## JID: 7 - Acción: Escritura - Dirección Física: 16 - Tamaño: 10\n"), 1);
    CU_ASSERT_EQUAL(contar_ocurrencias(contenido,
        "## JID: 7 - Acción: Lectura - Dirección Física: 16 - Tamaño: 10\n"), 1);
    CU_ASSERT_EQUAL(contar_ocurrencias(contenido, "Acción:"), 2);
    CU_ASSERT_EQUAL(contar_ocurrencias(contenido, "Tamaño: 0"), 0);
    CU_ASSERT_EQUAL(contar_ocurrencias(contenido, "[INFO]"), 2);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
    unlink(path_log);
}

static void test_memoria_deslockeo_paginas(void) {
    const char* path_off = "/tmp/test_deslock.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64));

    CU_ASSERT_TRUE(memoria_registrar_job(50));
    CU_ASSERT_EQUAL(memoria_asignar_espacio(50, 128), 0); // Pág 0 y 1

    CU_ASSERT_TRUE(memoria_cargar_pagina(50, 0));
    CU_ASSERT_TRUE(memoria_cargar_pagina(50, 1));

    // Lockear pág 0 y pág 1 accediendo via MMU
    int32_t m0 = memoria_obtener_marco_mmu(50, 0);
    int32_t m1 = memoria_obtener_marco_mmu(50, 1);
    CU_ASSERT_EQUAL(m0, 0);
    CU_ASSERT_EQUAL(m1, 1);

    t_entrada_pagina* e0 = memoria_obtener_entrada_pagina(50, 0);
    t_entrada_pagina* e1 = memoria_obtener_entrada_pagina(50, 1);
    t_marco* marco0 = memoria_obtener_marco(0);
    t_marco* marco1 = memoria_obtener_marco(1);

    CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e1);
    CU_ASSERT_PTR_NOT_NULL_FATAL(marco0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(marco1);

    CU_ASSERT_TRUE(e0->locked);
    CU_ASSERT_TRUE(e1->locked);
    CU_ASSERT_TRUE(marco0->locked);
    CU_ASSERT_TRUE(marco1->locked);

    // Ejecutar deslockeo
    CU_ASSERT_TRUE(memoria_deslockear_paginas_job(50));

    // Verificar que todas las páginas y marcos están deslockeados
    CU_ASSERT_FALSE(e0->locked);
    CU_ASSERT_FALSE(e1->locked);
    CU_ASSERT_FALSE(marco0->locked);
    CU_ASSERT_FALSE(marco1->locked);

    // Job inexistente debe devolver false
    CU_ASSERT_FALSE(memoria_deslockear_paginas_job(9999));

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_placa_socket_leer_escribir_y_deslockeo(void) {
    const char* path_off = "/tmp/test_sock_rw.dat";
    unlink(path_off);
    CU_ASSERT_TRUE_FATAL(offload_inicializar(path_off, 1024, 64, 0));
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(256, 64));
    memoria_usuario_set_retardo_memoria(0);

    CU_ASSERT_TRUE(memoria_registrar_job(100));
    CU_ASSERT_EQUAL(memoria_asignar_espacio(100, 64), 0); // Pág 0
    CU_ASSERT_TRUE(memoria_cargar_pagina(100, 0)); // Marco 0

    // Bloquear pág 0
    CU_ASSERT_EQUAL(memoria_obtener_marco_mmu(100, 0), 0);
    t_entrada_pagina* e0 = memoria_obtener_entrada_pagina(100, 0);
    t_marco* m0 = memoria_obtener_marco(0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
    CU_ASSERT_PTR_NOT_NULL_FATAL(m0);
    CU_ASSERT_TRUE(e0->locked);
    CU_ASSERT_TRUE(m0->locked);

    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
    cliente->socket = sv[0];
    cliente->modulo = CORE;
    strcpy(cliente->nombre, "CORE_RW_TEST");

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, cliente);

    // 1. Escritura por socket (PLACA_ESCRIBIR_MEMORIA)
    const char data_envio[] = "SOCKET_RW_SUCCESS";
    uint32_t tam_envio = sizeof(data_envio);
    enviar_placa_escribir_memoria(sv[1], 100, 0, tam_envio, data_envio);

    int cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_ESCRIBIR);
    t_buffer* buf_esc = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_esc);
    int32_t status_esc = OPERACION_ERROR;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_escribir(buf_esc->stream, buf_esc->size, &status_esc));
    CU_ASSERT_EQUAL(status_esc, OPERACION_OK);
    eliminar_buffer(buf_esc);

    CU_ASSERT_TRUE(e0->modificado);

    // 2. Lectura por socket (PLACA_LEER_MEMORIA)
    enviar_placa_leer_memoria(sv[1], 100, 0, tam_envio);

    cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_LEER);
    t_buffer* buf_leer = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_leer);
    void* datos_recibidos = NULL;
    uint32_t tam_recibido = 0;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_leer(buf_leer->stream, buf_leer->size, &datos_recibidos, &tam_recibido));
    CU_ASSERT_EQUAL(tam_recibido, tam_envio);
    CU_ASSERT_PTR_NOT_NULL_FATAL(datos_recibidos);
    CU_ASSERT_STRING_EQUAL((char*)datos_recibidos, data_envio);
    free(datos_recibidos);
    eliminar_buffer(buf_leer);

    // 3. Deslockeo por socket (PLACA_DESLOCKEO_PAGINAS)
    enviar_placa_deslockeo_paginas(sv[1], 100);

    cod_op = 0;
    CU_ASSERT_TRUE(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL) > 0);
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_DESLOCKEO);
    t_buffer* buf_dl = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf_dl);
    int32_t status_dl = OPERACION_ERROR;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_deslockeo(buf_dl->stream, buf_dl->size, &status_dl));
    CU_ASSERT_EQUAL(status_dl, OPERACION_OK);
    eliminar_buffer(buf_dl);

    CU_ASSERT_FALSE(e0->locked);
    CU_ASSERT_FALSE(m0->locked);

    close(sv[1]);
    pthread_join(hilo_cliente, NULL);

    memoria_usuario_destruir();
    offload_destruir();
    unlink(path_off);
}

static void test_placa_socket_obtener_tam_pagina(void) {
    CU_ASSERT_TRUE_FATAL(memoria_usuario_inicializar(2048, 128));

    int sv[2];
    CU_ASSERT_EQUAL_FATAL(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

    t_cliente_placa* cliente = malloc(sizeof(t_cliente_placa));
    cliente->socket = sv[0];
    cliente->modulo = CORE;
    strcpy(cliente->nombre, "CORE_TAMPAG_TEST");

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, cliente);

    enviar_placa_obtener_tam_pagina(sv[1]);

    int cod_op = 0;
    CU_ASSERT_EQUAL(recv(sv[1], &cod_op, sizeof(int), MSG_WAITALL), (ssize_t)sizeof(int));
    CU_ASSERT_EQUAL(cod_op, PLACA_RESPUESTA_TAM_PAGINA);

    t_buffer* buf = recibir_buffer(sv[1]);
    CU_ASSERT_PTR_NOT_NULL_FATAL(buf);
    uint32_t tam_pagina = 0;
    CU_ASSERT_TRUE(deserializar_placa_respuesta_tam_pagina(buf->stream, (uint32_t)buf->size, &tam_pagina));
    CU_ASSERT_EQUAL(tam_pagina, 128);
    eliminar_buffer(buf);

    close(sv[1]);
    pthread_join(hilo_cliente, NULL);

    memoria_usuario_destruir();
}

int main(void) {
    placa_logger = log_create("test_placa.log", "TEST_PLACA", 0, LOG_LEVEL_DEBUG);

    if (CUE_SUCCESS != CU_initialize_registry()) {
        log_destroy(placa_logger);
        return CU_get_error();
    }

    CU_pSuite suite = CU_add_suite("Suite_Placa_Memoria", NULL, NULL);
    if (suite == NULL) {
        CU_cleanup_registry();
        log_destroy(placa_logger);
        return CU_get_error();
    }

    if ((NULL == CU_add_test(suite, "test_placa_registrar_y_obtener_instrucciones", test_placa_registrar_y_obtener_instrucciones)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_fetch", test_placa_socket_fetch)) ||
        (NULL == CU_add_test(suite, "test_memoria_usuario_estructuras_base", test_memoria_usuario_estructuras_base)) ||
        (NULL == CU_add_test(suite, "test_memoria_usuario_locking_y_deslockeo", test_memoria_usuario_locking_y_deslockeo)) ||
        (NULL == CU_add_test(suite, "test_memoria_usuario_finalizar_job", test_memoria_usuario_finalizar_job)) ||
        (NULL == CU_add_test(suite, "test_offload_inicializacion_y_escritura_lectura", test_offload_inicializacion_y_escritura_lectura)) ||
        (NULL == CU_add_test(suite, "test_memoria_alloc_exitosa_y_fallo_espacio", test_memoria_alloc_exitosa_y_fallo_espacio)) ||
        (NULL == CU_add_test(suite, "test_memoria_free_liberacion_correcta", test_memoria_free_liberacion_correcta)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_alloc_y_free", test_placa_socket_alloc_y_free)) ||
        (NULL == CU_add_test(suite, "test_memoria_mmu_obtener_marco_y_page_fault", test_memoria_mmu_obtener_marco_y_page_fault)) ||
        (NULL == CU_add_test(suite, "test_memoria_reemplazo_lru", test_memoria_reemplazo_lru)) ||
        (NULL == CU_add_test(suite, "test_memoria_reemplazo_clock_m", test_memoria_reemplazo_clock_m)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_obtener_marco_y_cargar_pagina", test_placa_socket_obtener_marco_y_cargar_pagina)) ||
        (NULL == CU_add_test(suite, "test_memoria_lectura_y_escritura_fisica", test_memoria_lectura_y_escritura_fisica)) ||
        (NULL == CU_add_test(suite, "test_memoria_log_obligatorio_lectura_escritura", test_memoria_log_obligatorio_lectura_escritura)) ||
        (NULL == CU_add_test(suite, "test_memoria_deslockeo_paginas", test_memoria_deslockeo_paginas)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_leer_escribir_y_deslockeo", test_placa_socket_leer_escribir_y_deslockeo)) ||
        (NULL == CU_add_test(suite, "test_placa_socket_obtener_tam_pagina", test_placa_socket_obtener_tam_pagina))) {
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
