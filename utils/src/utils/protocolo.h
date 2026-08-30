#ifndef UTILS_PROTOCOLO_H_
#define UTILS_PROTOCOLO_H_

typedef enum {
	HANDSHAKE,
	MENSAJE
} op_code;

typedef enum {
	ID_PLANIFICADOR,
	ID_PLACA,
	ID_STORAGE,
	ID_CORE,
} t_id_modulo;
