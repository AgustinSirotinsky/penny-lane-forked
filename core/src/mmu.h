#ifndef MMU_H_
#define MMU_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <commons/log.h>
#include <utils/utils.h>

typedef enum {
    MMU_OP_LEER,
    MMU_OP_ESCRIBIR
} t_mmu_tipo_operacion;

typedef enum {
    MMU_RESULT_OK,
    MMU_RESULT_PAGE_FAULT,
    MMU_RESULT_ERROR
} t_mmu_resultado;

/*
 * Estructura de resultado de traducción individual
 */
typedef struct {
    uint32_t dir_fisica;
    uint32_t desplazamiento;
    uint32_t nro_pagina;
    int32_t  nro_marco;
} t_mmu_traduccion;

/*
 * Traduce una dirección lógica a física consultando a Placa (PLACA_OBTENER_MARCO).
 * Retorna true en caso de éxito, cargando dir_fisica y desplazamiento (y marco).
 * Retorna false si hubo Page Fault (nro_marco == -1 o PAGE_FAULT_DETECTADO),
 * cargando en pagina_fallida_out el número de página correspondiente.
 */
bool mmu_traducir_direccion(uint32_t jid,
                           uint32_t dir_logica,
                           int socket_placa,
                           uint32_t tam_pagina,
                           t_mmu_traduccion* traduccion_out,
                           uint32_t* pagina_fallida_out,
                           t_log* logger);

/*
 * Particiona y ejecuta accesos a memoria lógica (lectura o escritura)
 * dividiendo en bloques de páginas físicas contiguas según sea necesario.
 * Retorna MMU_RESULT_OK, MMU_RESULT_PAGE_FAULT o MMU_RESULT_ERROR.
 */
t_mmu_resultado mmu_acceso_memoria(uint32_t jid,
                                  uint32_t dir_logica,
                                  uint32_t tamanio,
                                  void* buffer_datos,
                                  t_mmu_tipo_operacion operacion,
                                  int socket_placa,
                                  uint32_t tam_pagina,
                                  uint32_t* pagina_fallida_out,
                                  t_log* logger);

/*
 * Helpers específicos para lectura y escritura particionada
 */
t_mmu_resultado mmu_leer_memoria(uint32_t jid,
                                uint32_t dir_logica,
                                uint32_t tamanio,
                                void* buffer_destino,
                                int socket_placa,
                                uint32_t tam_pagina,
                                uint32_t* pagina_fallida_out,
                                t_log* logger);

t_mmu_resultado mmu_escribir_memoria(uint32_t jid,
                                    uint32_t dir_logica,
                                    uint32_t tamanio,
                                    const void* buffer_origen,
                                    int socket_placa,
                                    uint32_t tam_pagina,
                                    uint32_t* pagina_fallida_out,
                                    t_log* logger);

/*
 * Envía la petición de deslockeo de páginas hacia Placa (PLACA_DESLOCKEO_PAGINAS)
 */
bool mmu_deslockear_paginas(uint32_t jid, int socket_placa, t_log* logger);

/*
 * Verifica que todas las páginas involucradas en un rango lógico [dir_logica, dir_logica + tamanio)
 * estén presentes en memoria física (sin modificar buffers ni datos).
 * Retorna true si todas las páginas están presentes.
 * Retorna false si alguna página genera Page Fault, informando pagina_fallida_out.
 */
bool mmu_verificar_rango(uint32_t jid,
                         uint32_t dir_logica,
                         uint32_t tamanio,
                         int socket_placa,
                         uint32_t tam_pagina,
                         uint32_t* pagina_fallida_out,
                         t_log* logger);

#endif /* MMU_H_ */
