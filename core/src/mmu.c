#include "mmu.h"

bool mmu_traducir_direccion(uint32_t jid,
                           uint32_t dir_logica,
                           int socket_placa,
                           uint32_t tam_pagina,
                           t_mmu_traduccion* traduccion_out,
                           uint32_t* pagina_fallida_out,
                           t_log* logger) {
    if (tam_pagina == 0 || socket_placa < 0) {
        if (logger != NULL) {
            log_error(logger, "Parámetros inválidos en mmu_traducir_direccion (tam_pagina=%u, socket=%d)",
                      tam_pagina, socket_placa);
        }
        return false;
    }

    uint32_t nro_pagina = dir_logica / tam_pagina;
    uint32_t desplazamiento = dir_logica % tam_pagina;

    enviar_placa_obtener_marco(socket_placa, jid, nro_pagina);

    int cod_op = 0;
    if (recv(socket_placa, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
        if (logger != NULL) {
            log_error(logger, "Error al recibir respuesta de Placa para marco JID %u Pág %u", jid, nro_pagina);
        }
        return false;
    }

    if (cod_op != PLACA_RESPUESTA_MARCO) {
        if (logger != NULL) {
            log_error(logger, "Opcode inesperado de Placa al solicitar marco: %d", cod_op);
        }
        return false;
    }

    t_buffer* buffer = recibir_buffer(socket_placa);
    if (buffer == NULL) {
        return false;
    }

    int32_t nro_marco = -1;
    deserializar_placa_respuesta_marco(buffer->stream, buffer->size, &nro_marco);
    eliminar_buffer(buffer);

    if (nro_marco >= 0) {
        uint32_t df = ((uint32_t)nro_marco * tam_pagina) + desplazamiento;
        if (traduccion_out != NULL) {
            traduccion_out->dir_fisica = df;
            traduccion_out->desplazamiento = desplazamiento;
            traduccion_out->nro_pagina = nro_pagina;
            traduccion_out->nro_marco = nro_marco;
        }
        if (logger != NULL) {
            log_debug(logger, "## JID: %u - Traducción MMU: DL %u -> DF %u (Pág: %u, Marco: %d, Offset: %u)",
                      jid, dir_logica, df, nro_pagina, nro_marco, desplazamiento);
        }
        return true;
    } else {
        if (pagina_fallida_out != NULL) {
            *pagina_fallida_out = nro_pagina;
        }
        if (logger != NULL) {
            log_info(logger, "## JID: %u - Page Fault - Página: %u", jid, nro_pagina);
        }
        return false;
    }
}

typedef struct {
    uint32_t dir_fisica;
    uint32_t tamanio;
    uint32_t offset;
} t_chunk_mmu;

t_mmu_resultado mmu_acceso_memoria(uint32_t jid,
                                  uint32_t dir_logica,
                                  uint32_t tamanio,
                                  void* buffer_datos,
                                  t_mmu_tipo_operacion operacion,
                                  int socket_placa,
                                  uint32_t tam_pagina,
                                  uint32_t* pagina_fallida_out,
                                  t_log* logger) {
    if (tamanio == 0) {
        return MMU_RESULT_OK;
    }

    if (tam_pagina == 0 || socket_placa < 0 || buffer_datos == NULL) {
        if (logger != NULL) {
            log_error(logger, "Parámetros inválidos en mmu_acceso_memoria");
        }
        return MMU_RESULT_ERROR;
    }

    // Estimar cantidad máxima de chunks
    uint32_t max_chunks = (tamanio / tam_pagina) + 2;
    t_chunk_mmu* chunks = malloc(sizeof(t_chunk_mmu) * max_chunks);
    if (chunks == NULL) {
        return MMU_RESULT_ERROR;
    }

    uint32_t bytes_procesados = 0;
    uint32_t cant_chunks = 0;

    // FASE 1: Traducir y validar todas las páginas involucradas antes de modificar memoria o buffers
    while (bytes_procesados < tamanio) {
        uint32_t dl_actual = dir_logica + bytes_procesados;
        uint32_t desplazamiento = dl_actual % tam_pagina;
        uint32_t espacio_en_pagina = tam_pagina - desplazamiento;
        uint32_t bytes_restantes = tamanio - bytes_procesados;
        uint32_t bytes_a_transferir = (bytes_restantes < espacio_en_pagina) ? bytes_restantes : espacio_en_pagina;

        t_mmu_traduccion trad;
        uint32_t pag_fault = 0;

        if (!mmu_traducir_direccion(jid, dl_actual, socket_placa, tam_pagina, &trad, &pag_fault, logger)) {
            if (pagina_fallida_out != NULL) {
                *pagina_fallida_out = pag_fault;
            }
            free(chunks);
            return MMU_RESULT_PAGE_FAULT;
        }

        chunks[cant_chunks].dir_fisica = trad.dir_fisica;
        chunks[cant_chunks].tamanio = bytes_a_transferir;
        chunks[cant_chunks].offset = bytes_procesados;
        cant_chunks++;

        bytes_procesados += bytes_a_transferir;
    }

    // FASE 2: Ejecutar transferencias de lectura o escritura en memoria física
    for (uint32_t i = 0; i < cant_chunks; i++) {
        if (operacion == MMU_OP_LEER) {
            if (logger != NULL) {
                log_info(logger, "## JID: %u - Acción: Lectura - Dirección Física: %u - Tamaño: %u",
                         jid, chunks[i].dir_fisica, chunks[i].tamanio);
            }

            enviar_placa_leer_memoria(socket_placa, jid, chunks[i].dir_fisica, chunks[i].tamanio);

            int cod_op = 0;
            if (recv(socket_placa, &cod_op, sizeof(int), MSG_WAITALL) <= 0 || cod_op != PLACA_RESPUESTA_LEER) {
                if (logger != NULL) {
                    log_error(logger, "Error al recibir opcode de lectura desde Placa (esperado %d, recibido %d)",
                              PLACA_RESPUESTA_LEER, cod_op);
                }
                free(chunks);
                return MMU_RESULT_ERROR;
            }

            t_buffer* buf = recibir_buffer(socket_placa);
            if (buf == NULL) {
                free(chunks);
                return MMU_RESULT_ERROR;
            }

            void* datos_leidos = NULL;
            uint32_t tam_leido = 0;
            if (!deserializar_placa_respuesta_leer(buf->stream, buf->size, &datos_leidos, &tam_leido) ||
                tam_leido != chunks[i].tamanio || datos_leidos == NULL) {
                if (datos_leidos != NULL) {
                    free(datos_leidos);
                }
                eliminar_buffer(buf);
                free(chunks);
                return MMU_RESULT_ERROR;
            }

            memcpy((char*)buffer_datos + chunks[i].offset, datos_leidos, chunks[i].tamanio);
            free(datos_leidos);
            eliminar_buffer(buf);
        } else if (operacion == MMU_OP_ESCRIBIR) {
            if (logger != NULL) {
                log_info(logger, "## JID: %u - Acción: Escritura - Dirección Física: %u - Tamaño: %u",
                         jid, chunks[i].dir_fisica, chunks[i].tamanio);
            }

            enviar_placa_escribir_memoria(socket_placa, jid, chunks[i].dir_fisica, chunks[i].tamanio,
                                          (const char*)buffer_datos + chunks[i].offset);

            int cod_op = 0;
            if (recv(socket_placa, &cod_op, sizeof(int), MSG_WAITALL) <= 0 || cod_op != PLACA_RESPUESTA_ESCRIBIR) {
                if (logger != NULL) {
                    log_error(logger, "Error al recibir opcode de escritura desde Placa (esperado %d, recibido %d)",
                              PLACA_RESPUESTA_ESCRIBIR, cod_op);
                }
                free(chunks);
                return MMU_RESULT_ERROR;
            }

            t_buffer* buf = recibir_buffer(socket_placa);
            if (buf == NULL) {
                free(chunks);
                return MMU_RESULT_ERROR;
            }

            int32_t status_esc = OPERACION_ERROR;
            if (!deserializar_placa_respuesta_escribir(buf->stream, buf->size, &status_esc) || status_esc != OPERACION_OK) {
                eliminar_buffer(buf);
                free(chunks);
                return MMU_RESULT_ERROR;
            }
            eliminar_buffer(buf);
        }
    }

    free(chunks);
    return MMU_RESULT_OK;
}

t_mmu_resultado mmu_leer_memoria(uint32_t jid,
                                uint32_t dir_logica,
                                uint32_t tamanio,
                                void* buffer_destino,
                                int socket_placa,
                                uint32_t tam_pagina,
                                uint32_t* pagina_fallida_out,
                                t_log* logger) {
    return mmu_acceso_memoria(jid, dir_logica, tamanio, buffer_destino, MMU_OP_LEER,
                              socket_placa, tam_pagina, pagina_fallida_out, logger);
}

t_mmu_resultado mmu_escribir_memoria(uint32_t jid,
                                    uint32_t dir_logica,
                                    uint32_t tamanio,
                                    const void* buffer_origen,
                                    int socket_placa,
                                    uint32_t tam_pagina,
                                    uint32_t* pagina_fallida_out,
                                    t_log* logger) {
    return mmu_acceso_memoria(jid, dir_logica, tamanio, (void*)buffer_origen, MMU_OP_ESCRIBIR,
                              socket_placa, tam_pagina, pagina_fallida_out, logger);
}

bool mmu_deslockear_paginas(uint32_t jid, int socket_placa, t_log* logger) {
    if (socket_placa < 0) {
        return true;
    }

    enviar_placa_deslockeo_paginas(socket_placa, jid);

    int cod_op = 0;
    if (recv(socket_placa, &cod_op, sizeof(int), MSG_WAITALL) <= 0) {
        if (logger != NULL) {
            log_warning(logger, "No se pudo recibir confirmación de deslockeo desde Placa");
        }
        return false;
    }

    if (cod_op == PLACA_RESPUESTA_DESLOCKEO) {
        t_buffer* buf = recibir_buffer(socket_placa);
        if (buf != NULL) {
            int32_t status = OPERACION_ERROR;
            deserializar_placa_respuesta_deslockeo(buf->stream, buf->size, &status);
            eliminar_buffer(buf);
            return status == OPERACION_OK;
        }
    }

    return true;
}

bool mmu_verificar_rango(uint32_t jid,
                         uint32_t dir_logica,
                         uint32_t tamanio,
                         int socket_placa,
                         uint32_t tam_pagina,
                         uint32_t* pagina_fallida_out,
                         t_log* logger) {
    if (tamanio == 0) {
        return true;
    }

    if (tam_pagina == 0 || socket_placa < 0) {
        return false;
    }

    uint32_t bytes_procesados = 0;
    while (bytes_procesados < tamanio) {
        uint32_t dl = dir_logica + bytes_procesados;
        t_mmu_traduccion trad;
        uint32_t pf = 0;

        if (!mmu_traducir_direccion(jid, dl, socket_placa, tam_pagina, &trad, &pf, logger)) {
            if (pagina_fallida_out != NULL) {
                *pagina_fallida_out = pf;
            }
            return false;
        }

        uint32_t desplazamiento = dl % tam_pagina;
        uint32_t espacio_en_pagina = tam_pagina - desplazamiento;
        uint32_t bytes_restantes = tamanio - bytes_procesados;
        uint32_t avance = (bytes_restantes < espacio_en_pagina) ? bytes_restantes : espacio_en_pagina;

        bytes_procesados += avance;
    }

    return true;
}

