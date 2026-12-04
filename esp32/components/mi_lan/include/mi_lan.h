// mi-gadget: comando lan.udp. Muse no puede abrir sockets UDP hacia la casa
// (su VM no tiene el túnel), así que le pide a la placa que mande el datagrama
// a la LAN y le devuelva las respuestas. Pensado para focos WiZ (UDP 38899).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MI_LAN_MAX_PAYLOAD 1024
#define MI_LAN_MAX_REPLY 1024
#define MI_LAN_MAX_REPLIES 16

typedef struct {
    uint32_t ip;      // orden de host
    uint16_t port;
    size_t len;
    uint8_t data[MI_LAN_MAX_REPLY];
} mi_lan_reply_t;

// Subred de la estación Wi-Fi, en orden de host.
typedef struct {
    uint32_t ip;
    uint32_t mask;
} mi_lan_net_t;

// Comprueba destino y puerto. dest == 0 con broadcast=true usa el broadcast de
// la subred. Devuelve NULL si es válido (y deja el destino en *out), o el motivo.
const char *mi_lan_check(const mi_lan_net_t *net, uint32_t dest, bool broadcast,
                         uint16_t port, const char *allowed_ports, uint32_t *out);

// Manda payload a dest:port y junta respuestas hasta timeout_ms o max_replies.
// Con unicast solo acepta respuestas de dest; con broadcast, de la subred.
// Devuelve el número de respuestas, o -1 con *err si no pudo mandar.
int mi_lan_exchange(const mi_lan_net_t *net, uint32_t dest, bool broadcast, uint16_t port,
                    const uint8_t *payload, size_t len, int timeout_ms,
                    mi_lan_reply_t *replies, int max_replies, const char **err);

#ifdef __cplusplus
}
#endif
