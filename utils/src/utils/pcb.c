#include "pcb.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

t_pcb* pcb_create(uint32_t jid, const char* path_script, double estimacion_inicial) {
    t_pcb* pcb = malloc(sizeof(t_pcb));
    if (pcb == NULL) {
        return NULL;
    }

    memset(pcb, 0, sizeof(t_pcb));

    pcb->jid = jid;
    pcb->estado = ESTADO_NEW;

    if (path_script != NULL) {
        pcb->path_script = strdup(path_script);
        if (pcb->path_script == NULL) {
            free(pcb);
            return NULL;
        }
    } else {
        pcb->path_script = NULL;
    }

    struct timeval tv;
    gettimeofday(&tv, NULL);
    pcb->tiempo_creacion = ((int64_t)tv.tv_sec) * 1000 + (tv.tv_usec / 1000);

    pcb->estimacion_rafaga = estimacion_inicial;

    return pcb;
}

void pcb_destroy(t_pcb* pcb) {
    if (pcb == NULL) {
        return;
    }

    if (pcb->path_script != NULL) {
        free(pcb->path_script);
        pcb->path_script = NULL;
    }

    free(pcb);
}

t_contexto_ejecucion* pcb_extraer_contexto(const t_pcb* pcb) {
    if (pcb == NULL) {
        return NULL;
    }

    t_contexto_ejecucion* contexto = malloc(sizeof(t_contexto_ejecucion));
    if (contexto == NULL) {
        return NULL;
    }

    contexto->jid = pcb->jid;
    contexto->registros = pcb->registros;

    return contexto;
}

void pcb_actualizar_contexto(t_pcb* pcb, const t_contexto_ejecucion* contexto) {
    if (pcb == NULL || contexto == NULL) {
        return;
    }

    pcb->registros = contexto->registros;
}

void contexto_destroy(t_contexto_ejecucion* contexto) {
    if (contexto == NULL) {
        return;
    }

    free(contexto);
}

void* serializar_contexto(const t_contexto_ejecucion* contexto, uint32_t* stream_size) {
    if (contexto == NULL) {
        if (stream_size != NULL) {
            *stream_size = 0;
        }
        return NULL;
    }

    uint32_t total_size = sizeof(uint32_t) + sizeof(t_registros_core);
    void* stream = malloc(total_size);
    if (stream == NULL) {
        if (stream_size != NULL) {
            *stream_size = 0;
        }
        return NULL;
    }

    memcpy(stream, &(contexto->jid), sizeof(uint32_t));
    memcpy((char*)stream + sizeof(uint32_t), &(contexto->registros), sizeof(t_registros_core));

    if (stream_size != NULL) {
        *stream_size = total_size;
    }

    return stream;
}

t_contexto_ejecucion* deserializar_contexto(const void* stream) {
    if (stream == NULL) {
        return NULL;
    }

    t_contexto_ejecucion* contexto = malloc(sizeof(t_contexto_ejecucion));
    if (contexto == NULL) {
        return NULL;
    }

    memcpy(&(contexto->jid), stream, sizeof(uint32_t));
    memcpy(&(contexto->registros), (const char*)stream + sizeof(uint32_t), sizeof(t_registros_core));

    return contexto;
}

void* serializar_desalojo(const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t* stream_size) {
    if (contexto == NULL) {
        if (stream_size != NULL) {
            *stream_size = 0;
        }
        return NULL;
    }

    uint32_t total_size = sizeof(t_contexto_ejecucion) + sizeof(uint32_t);
    void* stream = malloc(total_size);
    if (stream == NULL) {
        if (stream_size != NULL) {
            *stream_size = 0;
        }
        return NULL;
    }

    memcpy(stream, contexto, sizeof(t_contexto_ejecucion));
    uint32_t motivo_u32 = (uint32_t)motivo;
    memcpy((char*)stream + sizeof(t_contexto_ejecucion), &motivo_u32, sizeof(uint32_t));

    if (stream_size != NULL) {
        *stream_size = total_size;
    }

    return stream;
}

t_contexto_ejecucion* deserializar_desalojo(const void* stream, t_motivo_desalojo* motivo) {
    if (stream == NULL) {
        return NULL;
    }

    t_contexto_ejecucion* contexto = malloc(sizeof(t_contexto_ejecucion));
    if (contexto == NULL) {
        return NULL;
    }

    memcpy(contexto, stream, sizeof(t_contexto_ejecucion));

    if (motivo != NULL) {
        uint32_t motivo_u32 = 0;
        memcpy(&motivo_u32, (const char*)stream + sizeof(t_contexto_ejecucion), sizeof(uint32_t));
        *motivo = (t_motivo_desalojo)motivo_u32;
    }

    return contexto;
}

void* serializar_desalojo_con_parametro(const t_contexto_ejecucion* contexto, t_motivo_desalojo motivo, uint32_t parametro, uint32_t* stream_size) {
    if (contexto == NULL) {
        if (stream_size != NULL) *stream_size = 0;
        return NULL;
    }

    uint32_t total_size = sizeof(t_contexto_ejecucion) + 2 * sizeof(uint32_t);
    void* stream = malloc(total_size);
    if (stream == NULL) {
        if (stream_size != NULL) *stream_size = 0;
        return NULL;
    }

    memcpy(stream, contexto, sizeof(t_contexto_ejecucion));
    uint32_t motivo_u32 = (uint32_t)motivo;
    memcpy((char*)stream + sizeof(t_contexto_ejecucion), &motivo_u32, sizeof(uint32_t));
    memcpy((char*)stream + sizeof(t_contexto_ejecucion) + sizeof(uint32_t), &parametro, sizeof(uint32_t));

    if (stream_size != NULL) {
        *stream_size = total_size;
    }
    return stream;
}

bool deserializar_desalojo_parametro(const void* stream, uint32_t size, uint32_t* parametro) {
    if (stream == NULL || parametro == NULL) return false;
    uint32_t offset = sizeof(t_contexto_ejecucion) + sizeof(uint32_t);
    if (size < offset + sizeof(uint32_t)) return false;
    memcpy(parametro, (const char*)stream + offset, sizeof(uint32_t));
    return true;
}
