#include "consola.h"
#include "main.h"

#include <readline/history.h>

// WRITE acepta hasta 20 bytes (40 dígitos hexa)
#define WRITE_MAX_BYTES 20

static const char* mensaje_resultado(t_fs_resultado resultado) {
    switch (resultado) {
        case FS_OK:                     return "OK";
        case FS_ERROR_NO_EXISTE:        return "el checkpoint no existe";
        case FS_ERROR_SIN_ESPACIO:      return "falta de espacio en FAT";
        case FS_ERROR_DIRECTORIO_LLENO: return "directorio lleno";
        case FS_ERROR_NOMBRE_INVALIDO:  return "nombre inválido (1 a 22 caracteres)";
        case FS_ERROR_IO:               return "error de lectura/escritura en el volumen";
    }
    return "error desconocido";
}

// Valor de un dígito hexa, o -1 si no lo es
static int valor_hexa(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void mostrar_ayuda(void) {
    printf("Comandos disponibles:\n");
    printf("  INFO                                 contenido del superbloque\n");
    printf("  LS                                   entradas del directorio\n");
    printf("  CAT <CheckpointName> <cantBytes>     primeros cantBytes en hexadecimal\n");
    printf("  WRITE <CheckpointName> <hexaContent> escribe/crea con hasta %d bytes hexa\n", WRITE_MAX_BYTES);
    printf("  RM <CheckpointName>                  borra el checkpoint\n");
}

static void comando_info(void) {
    t_superbloque sb;
    if (!fs_leer_superbloque(storage_fs, &sb)) {
        printf("INFO: no se pudo leer el superbloque\n");
        return;
    }
    printf("Superbloque:\n");
    printf("  Firma:                  %.*s\n", FS_MAGIC_LEN, sb.firma);
    printf("  Tamaño de bloque:       %u bytes\n", sb.tam_bloque);
    printf("  Cantidad de bloques:    %u\n", sb.cant_bloques);
    printf("  Bloques del directorio: %u\n", sb.bloques_directorio);
}

static void comando_ls(void) {
    t_list* entradas = fs_listar_directorio(storage_fs);

    printf("%-8s  %-22s  %10s  %14s\n", "ESTADO", "NOMBRE", "BYTES", "BLOQUE INICIAL");
    for (int i = 0; i < list_size(entradas); i++) {
        t_entrada_directorio* e = list_get(entradas, i);
        printf("%-8s  %-22s  %10u  %14u\n",
               e->estado == FS_ENTRADA_OCUPADA ? "OCUPADA" : "LIBRE",
               e->nombre, e->tamanio, e->bloque_inicial);
    }
    printf("%d de %u entradas ocupadas\n", list_size(entradas), storage_fs->cant_entradas_dir);

    list_destroy_and_destroy_elements(entradas, free);
}

static void comando_cat(char* nombre, char* cant_bytes_str) {
    char* fin;
    long cant_bytes = strtol(cant_bytes_str, &fin, 10);
    if (*fin != '\0' || cant_bytes <= 0) {
        printf("CAT: cantBytes debe ser un entero positivo\n");
        return;
    }
    uint32_t max_bytes = (cant_bytes > (long) UINT32_MAX) ? UINT32_MAX : (uint32_t) cant_bytes;

    void* contenido = NULL;
    uint32_t leidos = 0;
    uint32_t tamanio_total = 0;
    t_fs_resultado resultado = fs_cargar(storage_fs, nombre, max_bytes, &contenido, &leidos, &tamanio_total);
    if (resultado != FS_OK) {
        printf("CAT %s: %s\n", nombre, mensaje_resultado(resultado));
        return;
    }

    // 16 bytes por línea, con el offset al principio
    uint8_t* bytes = contenido;
    for (uint32_t i = 0; i < leidos; i++) {
        if (i % 16 == 0) printf("%s%08X: ", i == 0 ? "" : "\n", i);
        printf("%02X ", bytes[i]);
    }
    printf("\n%u de %u bytes\n", leidos, tamanio_total);

    free(contenido);
}

static void comando_write(char* nombre, char* hexa) {
    size_t largo = strlen(hexa);
    if (largo == 0 || largo % 2 != 0 || largo > WRITE_MAX_BYTES * 2) {
        printf("WRITE: hexaContent debe tener una cantidad par de dígitos, hasta %d bytes\n", WRITE_MAX_BYTES);
        return;
    }

    // Cada par de dígitos hexa es un byte
    uint8_t bytes[WRITE_MAX_BYTES];
    for (size_t i = 0; i < largo / 2; i++) {
        int alto = valor_hexa(hexa[2 * i]);
        int bajo = valor_hexa(hexa[2 * i + 1]);
        if (alto < 0 || bajo < 0) {
            printf("WRITE: '%c%c' no es un byte hexadecimal válido\n", hexa[2 * i], hexa[2 * i + 1]);
            return;
        }
        bytes[i] = (uint8_t) (alto * 16 + bajo);
    }

    t_fs_resultado resultado = fs_guardar(storage_fs, nombre, bytes, (uint32_t) (largo / 2));
    if (resultado == FS_OK) {
        printf("WRITE %s: %zu bytes escritos\n", nombre, largo / 2);
    } else {
        printf("WRITE %s: %s\n", nombre, mensaje_resultado(resultado));
    }
}

static void comando_rm(char* nombre) {
    t_fs_resultado resultado = fs_eliminar(storage_fs, nombre);
    if (resultado == FS_OK) {
        printf("RM %s: eliminado\n", nombre);
    } else {
        printf("RM %s: %s\n", nombre, mensaje_resultado(resultado));
    }
}

static void ejecutar_comando(char* linea) {
    char** args = string_split(linea, " ");
    int cant = string_array_size(args);
    string_to_upper(args[0]);

    if (strcmp(args[0], "INFO") == 0 && cant == 1) {
        comando_info();
    } else if (strcmp(args[0], "LS") == 0 && cant == 1) {
        comando_ls();
    } else if (strcmp(args[0], "CAT") == 0 && cant == 3) {
        comando_cat(args[1], args[2]);
    } else if (strcmp(args[0], "WRITE") == 0 && cant == 3) {
        comando_write(args[1], args[2]);
    } else if (strcmp(args[0], "RM") == 0 && cant == 2) {
        comando_rm(args[1]);
    } else {
        mostrar_ayuda();
    }

    string_array_destroy(args);
}

void* atender_consola(void* arg) {
    (void)arg;
    char* linea;
    while ((linea = readline("storage> ")) != NULL) {
        string_trim(&linea);
        if (!string_is_empty(linea)) {
            add_history(linea);
            ejecutar_comando(linea);
        }
        free(linea);
    }
    return NULL;
}
