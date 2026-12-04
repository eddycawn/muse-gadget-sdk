// mi-gadget: el comando lan.udp del lado de link.register / link.invoke.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

// Igual que noise_ctrl_send_command_result(): se queda con `result`.
typedef void (*mi_lan_result_fn)(uint64_t session_generation, const char *request_id, cJSON *result);

// Agrega lan.udp a commands_v2 (nada si CONFIG_MI_LAN_UDP_ENABLE está apagado).
void mi_lan_register_commands(cJSON *commands);

// true si el comando era lan.udp: el resultado llega por `send`, ahora (error de
// parámetros) o desde una tarea propia cuando terminan las respuestas.
bool mi_lan_invoke(const char *command, const cJSON *params, uint64_t session_generation,
                   const char *request_id, mi_lan_result_fn send);

#ifdef __cplusplus
}
#endif
