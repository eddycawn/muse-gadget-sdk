// mi-gadget: lan.udp como comando de la placa (link.invoke). Valida rápido en el
// hilo de la sesión y hace el intercambio UDP en una tarea propia.

#include "mi_lan_cmd.h"

#include "sdkconfig.h"

#if CONFIG_MI_LAN_UDP_ENABLE

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mi_lan.h"

static const char *TAG = "mi_lan";

#define MAX_INFLIGHT 2
#define MAX_RESULT_PAYLOAD 6144     /* bytes de respuestas devueltos en total */
#define STACK_BYTES (6 * 1024)

typedef struct {
    mi_lan_net_t net;
    uint32_t dest;
    bool broadcast;
    uint16_t port;
    int timeout_ms;
    int max_replies;
    size_t len;
    uint8_t payload[MI_LAN_MAX_PAYLOAD];
    uint64_t gen;
    char *request_id;
    mi_lan_result_fn send;
    mi_lan_reply_t replies[MI_LAN_MAX_REPLIES];
} job_t;

static atomic_int s_inflight;

static cJSON *error_result(const char *code, const char *message)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", false);
    cJSON *e = cJSON_AddObjectToObject(r, "error");
    cJSON_AddStringToObject(e, "code", code);
    cJSON_AddStringToObject(e, "message", message);
    return r;
}

static void ip_port(char *out, size_t cap, uint32_t ip, uint16_t port)
{
    snprintf(out, cap, "%u.%u.%u.%u:%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16) & 255,
             (unsigned)(ip >> 8) & 255, (unsigned)ip & 255, port);
}

/* Texto si es UTF-8 imprimible (lo normal: JSON), si no base64. */
static bool is_text(const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t c = d[i];
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') return false;
        if (c == 0x7f) return false;
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0 || i + extra >= n + (extra ? 0 : 1)) return false;
        for (int k = 1; k <= extra; k++) {
            if ((d[i + k] & 0xC0) != 0x80) return false;
        }
        i += extra + 1;
    }
    return true;
}

static char *base64(const uint8_t *d, size_t n)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = malloc(4 * ((n + 2) / 3) + 1), *p = o;
    if (!o) return NULL;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        *p++ = T[(v >> 18) & 63];
        *p++ = T[(v >> 12) & 63];
        *p++ = i + 1 < n ? T[(v >> 6) & 63] : '=';
        *p++ = i + 2 < n ? T[v & 63] : '=';
    }
    *p = 0;
    return o;
}

static void worker(void *arg)
{
    job_t *j = arg;
    const char *err = NULL;
    int n = mi_lan_exchange(&j->net, j->dest, j->broadcast, j->port, j->payload, j->len,
                            j->timeout_ms, j->replies, j->max_replies, &err);
    char to[24];
    ip_port(to, sizeof(to), j->dest, j->port);
    cJSON *r;
    if (n < 0) {
        ESP_LOGW(TAG, "lan.udp -> %s: %s", to, err);
        r = error_result("send_failed", err);
    } else {
        ESP_LOGI(TAG, "lan.udp -> %s (%u bytes%s): %d respuesta(s)", to, (unsigned)j->len,
                 j->broadcast ? ", broadcast" : "", n);
        r = cJSON_CreateObject();
        cJSON_AddBoolToObject(r, "ok", true);
        cJSON_AddStringToObject(r, "to", to);
        cJSON *arr = cJSON_AddArrayToObject(r, "replies");
        size_t total = 0;
        for (int i = 0; i < n; i++) {
            if (total + j->replies[i].len > MAX_RESULT_PAYLOAD) {
                cJSON_AddBoolToObject(r, "truncated", true);
                break;
            }
            total += j->replies[i].len;
            cJSON *it = cJSON_CreateObject();
            char from[24];
            ip_port(from, sizeof(from), j->replies[i].ip, j->replies[i].port);
            cJSON_AddStringToObject(it, "from", from);
            if (is_text(j->replies[i].data, j->replies[i].len)) {
                char *s = strndup((const char *)j->replies[i].data, j->replies[i].len);
                if (s) cJSON_AddStringToObject(it, "payload", s);
                free(s);
            } else {
                char *b = base64(j->replies[i].data, j->replies[i].len);
                if (b) cJSON_AddStringToObject(it, "payload_base64", b);
                free(b);
            }
            cJSON_AddItemToArray(arr, it);
        }
    }
    j->send(j->gen, j->request_id, r);
    free(j->request_id);
    heap_caps_free(j);
    atomic_fetch_sub(&s_inflight, 1);
    vTaskDeleteWithCaps(NULL);
}

static bool station_net(mi_lan_net_t *net)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!sta || esp_netif_get_ip_info(sta, &info) != ESP_OK || info.ip.addr == 0) {
        return false;
    }
    net->ip = ntohl(info.ip.addr);
    net->mask = ntohl(info.netmask.addr);
    return true;
}

void mi_lan_register_commands(cJSON *commands)
{
    /* Corto: link.register tiene 8 KB para todo. La skill de WiZ explica el resto. */
    cJSON *c = cJSON_CreateObject();
    cJSON_AddStringToObject(c, "description",
                            "Send one UDP datagram to a home-LAN host (or broadcast) on an allowed port "
                            "(" CONFIG_MI_LAN_UDP_PORTS ") and return the replies. For WiZ bulbs.");
    cJSON *req = cJSON_AddObjectToObject(c, "required");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(req, "port"), "type", "integer");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(req, "payload"), "type", "string");
    cJSON *opt = cJSON_AddObjectToObject(c, "optional");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(opt, "host"), "type", "string");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(opt, "broadcast"), "type", "boolean");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(opt, "timeout_ms"), "type", "integer");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(opt, "max_replies"), "type", "integer");
    cJSON_AddItemToObject(commands, "lan.udp", c);
    cJSON_AddNumberToObject(c, "timeout_ms", CONFIG_MI_LAN_UDP_MAX_TIMEOUT_MS + 5000);
}

static int clamp_int(const cJSON *v, int dflt, int lo, int hi)
{
    if (!cJSON_IsNumber(v)) return dflt;
    int x = (int)v->valuedouble;
    return x < lo ? lo : x > hi ? hi : x;
}

bool mi_lan_invoke(const char *command, const cJSON *params, uint64_t gen,
                   const char *request_id, mi_lan_result_fn send)
{
    if (!command || strcmp(command, "lan.udp") != 0) {
        return false;
    }
    const cJSON *port_j = cJSON_GetObjectItem(params, "port");
    const cJSON *payload_j = cJSON_GetObjectItem(params, "payload");
    const cJSON *host_j = cJSON_GetObjectItem(params, "host");
    bool broadcast = cJSON_IsTrue(cJSON_GetObjectItem(params, "broadcast"));
    if (!cJSON_IsNumber(port_j) || port_j->valuedouble < 1 || port_j->valuedouble > 65535
        || !cJSON_IsString(payload_j) || (!broadcast && !cJSON_IsString(host_j))) {
        send(gen, request_id, error_result("bad_params", "port, payload y host (o broadcast:true) son obligatorios"));
        return true;
    }
    uint32_t dest = 0;
    if (cJSON_IsString(host_j)) {
        struct in_addr a;
        if (inet_aton(host_j->valuestring, &a) == 0) {
            send(gen, request_id, error_result("bad_params", "host debe ser una IPv4"));
            return true;
        }
        dest = ntohl(a.s_addr);
    }
    size_t len = strlen(payload_j->valuestring);
    if (len == 0 || len > MI_LAN_MAX_PAYLOAD) {
        send(gen, request_id, error_result("bad_params", "payload vacío o mayor a 1024 bytes"));
        return true;
    }
    mi_lan_net_t net;
    if (!station_net(&net)) {
        send(gen, request_id, error_result("no_network", "la placa no tiene IP en el Wi-Fi"));
        return true;
    }
    uint32_t out;
    uint16_t port = (uint16_t)port_j->valuedouble;
    const char *why = mi_lan_check(&net, dest, broadcast, port, CONFIG_MI_LAN_UDP_PORTS, &out);
    if (why) {
        send(gen, request_id, error_result("refused", why));
        return true;
    }
    if (atomic_fetch_add(&s_inflight, 1) >= MAX_INFLIGHT) {
        atomic_fetch_sub(&s_inflight, 1);
        send(gen, request_id, error_result("busy", "ya hay dos lan.udp en curso"));
        return true;
    }
    job_t *j = heap_caps_calloc(1, sizeof(*j), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *id = j ? strdup(request_id) : NULL;
    if (!j || !id) {
        heap_caps_free(j);
        free(id);
        atomic_fetch_sub(&s_inflight, 1);
        send(gen, request_id, error_result("out_of_memory", "sin memoria"));
        return true;
    }
    j->net = net;
    j->broadcast = out == ((net.ip & net.mask) | ~net.mask);
    j->dest = out;
    j->port = port;
    j->timeout_ms = clamp_int(cJSON_GetObjectItem(params, "timeout_ms"), 1500, 100, CONFIG_MI_LAN_UDP_MAX_TIMEOUT_MS);
    j->max_replies = clamp_int(cJSON_GetObjectItem(params, "max_replies"), j->broadcast ? MI_LAN_MAX_REPLIES : 1,
                               1, MI_LAN_MAX_REPLIES);
    j->len = len;
    memcpy(j->payload, payload_j->valuestring, len);
    j->gen = gen;
    j->request_id = id;
    j->send = send;
    if (xTaskCreatePinnedToCoreWithCaps(worker, "mi_lan", STACK_BYTES, j, 4, NULL, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        free(id);
        heap_caps_free(j);
        atomic_fetch_sub(&s_inflight, 1);
        send(gen, request_id, error_result("out_of_memory", "no se pudo crear la tarea"));
    }
    return true;
}

#else  /* !CONFIG_MI_LAN_UDP_ENABLE */

void mi_lan_register_commands(cJSON *commands) { (void)commands; }

bool mi_lan_invoke(const char *command, const cJSON *params, uint64_t gen,
                   const char *request_id, mi_lan_result_fn send)
{
    (void)command; (void)params; (void)gen; (void)request_id; (void)send;
    return false;
}

#endif
