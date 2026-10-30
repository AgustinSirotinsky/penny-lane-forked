#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "offload.h"

typedef struct {
    char*           path_archivo;
    int             fd_archivo;
    uint32_t        tam_offload;
    uint32_t        tam_pagina;
    uint32_t        cant_slots;
    uint32_t        retardo_offload;
    char*           bitarray_buffer;
    t_bitarray*     bitarray;
    pthread_mutex_t mutex_offload;
    bool            inicializado;
} t_offload_control;

static t_offload_control offload_ctrl = {
    .path_archivo = NULL,
    .fd_archivo = -1,
    .tam_offload = 0,
    .tam_pagina = 0,
    .cant_slots = 0,
    .retardo_offload = 0,
    .bitarray_buffer = NULL,
    .bitarray = NULL,
    .inicializado = false
};

bool offload_inicializar(const char* path_offload, uint32_t tam_offload, uint32_t tam_pagina, uint32_t retardo_offload) {
    if (path_offload == NULL || tam_offload == 0 || tam_pagina == 0 || (tam_offload % tam_pagina != 0)) {
        return false;
    }

    if (offload_ctrl.inicializado) {
        return true;
    }

    // 1. Abrir o crear el archivo de Offload
    int fd = open(path_offload, O_RDWR | O_CREAT, 0664);
    if (fd == -1) {
        perror("Error al abrir/crear archivo de Offload");
        return false;
    }

    // 2. Truncar el archivo al tamaño fijado por configuración
    if (ftruncate(fd, (off_t)tam_offload) != 0) {
        perror("Error en ftruncate de archivo Offload");
        close(fd);
        return false;
    }

    offload_ctrl.cant_slots = tam_offload / tam_pagina;
    size_t bytes_bitarray = (offload_ctrl.cant_slots + 7) / 8;

    // 3. Crear buffer y bitarray de commons
    offload_ctrl.bitarray_buffer = calloc(bytes_bitarray, sizeof(char));
    if (offload_ctrl.bitarray_buffer == NULL) {
        close(fd);
        return false;
    }

    offload_ctrl.bitarray = bitarray_create_with_mode(offload_ctrl.bitarray_buffer, bytes_bitarray, LSB_FIRST);
    if (offload_ctrl.bitarray == NULL) {
        free(offload_ctrl.bitarray_buffer);
        offload_ctrl.bitarray_buffer = NULL;
        close(fd);
        return false;
    }

    offload_ctrl.path_archivo = strdup(path_offload);
    offload_ctrl.fd_archivo = fd;
    offload_ctrl.tam_offload = tam_offload;
    offload_ctrl.tam_pagina = tam_pagina;
    offload_ctrl.retardo_offload = retardo_offload;

    pthread_mutex_init(&offload_ctrl.mutex_offload, NULL);
    offload_ctrl.inicializado = true;

    return true;
}

void offload_destruir(void) {
    if (!offload_ctrl.inicializado) {
        return;
    }

    pthread_mutex_lock(&offload_ctrl.mutex_offload);

    if (offload_ctrl.fd_archivo >= 0) {
        fdatasync(offload_ctrl.fd_archivo);
        close(offload_ctrl.fd_archivo);
        offload_ctrl.fd_archivo = -1;
    }

    if (offload_ctrl.bitarray != NULL) {
        bitarray_destroy(offload_ctrl.bitarray);
        offload_ctrl.bitarray = NULL;
    }

    if (offload_ctrl.bitarray_buffer != NULL) {
        free(offload_ctrl.bitarray_buffer);
        offload_ctrl.bitarray_buffer = NULL;
    }

    if (offload_ctrl.path_archivo != NULL) {
        free(offload_ctrl.path_archivo);
        offload_ctrl.path_archivo = NULL;
    }

    offload_ctrl.inicializado = false;

    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    pthread_mutex_destroy(&offload_ctrl.mutex_offload);
}

bool offload_esta_inicializado(void) {
    return offload_ctrl.inicializado;
}

int32_t offload_reservar_slot(void) {
    if (!offload_ctrl.inicializado) return -1;

    pthread_mutex_lock(&offload_ctrl.mutex_offload);
    for (uint32_t i = 0; i < offload_ctrl.cant_slots; i++) {
        if (!bitarray_test_bit(offload_ctrl.bitarray, i)) {
            bitarray_set_bit(offload_ctrl.bitarray, i);
            pthread_mutex_unlock(&offload_ctrl.mutex_offload);
            return (int32_t)i;
        }
    }
    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return -1;
}

bool offload_reservar_slots(uint32_t cant_requerida, uint32_t* slots_asignados) {
    if (!offload_ctrl.inicializado || cant_requerida == 0 || slots_asignados == NULL) {
        return false;
    }

    pthread_mutex_lock(&offload_ctrl.mutex_offload);

    // 1. Contar slots libres disponibles
    uint32_t libres = 0;
    for (uint32_t i = 0; i < offload_ctrl.cant_slots; i++) {
        if (!bitarray_test_bit(offload_ctrl.bitarray, i)) {
            libres++;
            if (libres == cant_requerida) break;
        }
    }

    if (libres < cant_requerida) {
        pthread_mutex_unlock(&offload_ctrl.mutex_offload);
        return false;
    }

    // 2. Asignar atómicamente los slots
    uint32_t asignados = 0;
    for (uint32_t i = 0; i < offload_ctrl.cant_slots && asignados < cant_requerida; i++) {
        if (!bitarray_test_bit(offload_ctrl.bitarray, i)) {
            bitarray_set_bit(offload_ctrl.bitarray, i);
            slots_asignados[asignados++] = i;
        }
    }

    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return true;
}

void offload_liberar_slot(uint32_t nro_slot) {
    if (!offload_ctrl.inicializado) return;

    pthread_mutex_lock(&offload_ctrl.mutex_offload);
    if (nro_slot < offload_ctrl.cant_slots) {
        bitarray_clean_bit(offload_ctrl.bitarray, nro_slot);
    }
    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
}

bool offload_hay_espacio(uint32_t cant_slots_requeridos) {
    if (!offload_ctrl.inicializado) return false;

    pthread_mutex_lock(&offload_ctrl.mutex_offload);
    uint32_t libres = 0;
    for (uint32_t i = 0; i < offload_ctrl.cant_slots; i++) {
        if (!bitarray_test_bit(offload_ctrl.bitarray, i)) {
            libres++;
            if (libres >= cant_slots_requeridos) {
                pthread_mutex_unlock(&offload_ctrl.mutex_offload);
                return true;
            }
        }
    }
    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return false;
}

bool offload_escribir_pagina(uint32_t nro_slot, const void* buffer) {
    if (!offload_ctrl.inicializado || buffer == NULL || nro_slot >= offload_ctrl.cant_slots) {
        return false;
    }

    pthread_mutex_lock(&offload_ctrl.mutex_offload);

    if (offload_ctrl.retardo_offload > 0) {
        usleep(offload_ctrl.retardo_offload * 1000);
    }

    off_t offset = (off_t)nro_slot * (off_t)offload_ctrl.tam_pagina;
    ssize_t escritos = pwrite(offload_ctrl.fd_archivo, buffer, offload_ctrl.tam_pagina, offset);

    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return (escritos == (ssize_t)offload_ctrl.tam_pagina);
}

bool offload_leer_pagina(uint32_t nro_slot, void* buffer) {
    if (!offload_ctrl.inicializado || buffer == NULL || nro_slot >= offload_ctrl.cant_slots) {
        return false;
    }

    pthread_mutex_lock(&offload_ctrl.mutex_offload);

    if (offload_ctrl.retardo_offload > 0) {
        usleep(offload_ctrl.retardo_offload * 1000);
    }

    off_t offset = (off_t)nro_slot * (off_t)offload_ctrl.tam_pagina;
    ssize_t leidos = pread(offload_ctrl.fd_archivo, buffer, offload_ctrl.tam_pagina, offset);

    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return (leidos == (ssize_t)offload_ctrl.tam_pagina);
}

uint32_t offload_slots_libres(void) {
    if (!offload_ctrl.inicializado) return 0;

    pthread_mutex_lock(&offload_ctrl.mutex_offload);
    uint32_t libres = 0;
    for (uint32_t i = 0; i < offload_ctrl.cant_slots; i++) {
        if (!bitarray_test_bit(offload_ctrl.bitarray, i)) {
            libres++;
        }
    }
    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return libres;
}

uint32_t offload_slots_ocupados(void) {
    if (!offload_ctrl.inicializado) return 0;

    pthread_mutex_lock(&offload_ctrl.mutex_offload);
    uint32_t ocupados = 0;
    for (uint32_t i = 0; i < offload_ctrl.cant_slots; i++) {
        if (bitarray_test_bit(offload_ctrl.bitarray, i)) {
            ocupados++;
        }
    }
    pthread_mutex_unlock(&offload_ctrl.mutex_offload);
    return ocupados;
}

uint32_t offload_slots_totales(void) {
    return offload_ctrl.cant_slots;
}

uint32_t offload_tam_total(void) {
    return offload_ctrl.tam_offload;
}
