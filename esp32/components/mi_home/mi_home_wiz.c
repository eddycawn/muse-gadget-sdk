// mi-gadget: focos WiZ desde la placa (UDP 38899 por el núcleo de mi_lan).
// Una tarea propia: busca por broadcast, lee getPilot y manda setPilot a todos.
// La UI solo deja pedidos (el último gana) y lee una vista resumida.

#include "mi_home.h"

#include <string.h>

#if CONFIG_MI_HOME_ENABLE

#include <stdio.h>

#include <arpa/inet.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mi_lan.h"

static const char *TAG = "mi_home";

#define WIZ_PORT 38899
#define DISCOVER_MS 1500
#define SET_TIMEOUT_MS 400
#define MIN_GAP_MS 120          /* entre comandos: el arrastre de la rueda manda muchos */

typedef struct {
    uint32_t ip;
    bool on;
    int dimming;
    uint8_t r, g, b;
    int temp;
    int scene;
} bulb_t;

static SemaphoreHandle_t s_mu;
static TaskHandle_t s_task;
static bulb_t s_bulbs[MI_WIZ_MAX];
static int s_count;
static bool s_searching;
static bool s_want_refresh;
static bool s_have_pending;
static mi_wiz_pilot_t s_pending;
static uint32_t s_version;
static mi_lan_reply_t *s_replies;   /* PSRAM: MI_LAN_MAX_REPLIES x 1 KB */

static bool station(mi_lan_net_t *net)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!sta || esp_netif_get_ip_info(sta, &info) != ESP_OK || info.ip.addr == 0) return false;
    net->ip = ntohl(info.ip.addr);
    net->mask = ntohl(info.netmask.addr);
    return true;
}

static int jint(const cJSON *o, const char *k, int dflt)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : dflt;
}

static void parse_pilot(const mi_lan_reply_t *rp, bulb_t *b)
{
    cJSON *root = cJSON_ParseWithLength((const char *)rp->data, rp->len);
    const cJSON *res = root ? cJSON_GetObjectItem(root, "result") : NULL;
    b->ip = rp->ip;
    if (cJSON_IsObject(res)) {
        b->on = cJSON_IsTrue(cJSON_GetObjectItem(res, "state"));
        b->dimming = jint(res, "dimming", 100);
        b->r = (uint8_t)jint(res, "r", 0);
        b->g = (uint8_t)jint(res, "g", 0);
        b->b = (uint8_t)jint(res, "b", 0);
        b->temp = jint(res, "temp", 0);
        b->scene = jint(res, "sceneId", 0);
    }
    cJSON_Delete(root);
}

static void discover(void)
{
    mi_lan_net_t net;
    if (!station(&net)) {
        ESP_LOGW(TAG, "sin Wi-Fi: no busco focos");
        return;
    }
    uint32_t bcast;
    if (mi_lan_check(&net, 0, true, WIZ_PORT, "38899", &bcast)) return;
    static const char Q[] = "{\"method\":\"getPilot\",\"params\":{}}";
    const char *err;
    int n = mi_lan_exchange(&net, bcast, true, WIZ_PORT, (const uint8_t *)Q, sizeof(Q) - 1, DISCOVER_MS,
                            s_replies, MI_LAN_MAX_REPLIES, &err);
    bulb_t found[MI_WIZ_MAX];
    int count = 0;
    for (int i = 0; i < n && count < MI_WIZ_MAX; i++) {
        bool dup = false;
        for (int k = 0; k < count; k++) dup |= found[k].ip == s_replies[i].ip;
        if (dup) continue;
        memset(&found[count], 0, sizeof(found[count]));
        parse_pilot(&s_replies[i], &found[count]);
        count++;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    memcpy(s_bulbs, found, sizeof(found[0]) * count);
    s_count = count;
    s_version++;
    xSemaphoreGive(s_mu);
    ESP_LOGI(TAG, "%d foco(s) WiZ", count);
}

static void send_pilot(const mi_wiz_pilot_t *p)
{
    char body[200];
    int o = snprintf(body, sizeof(body), "{\"method\":\"setPilot\",\"params\":{");
    const char *sep = "";
    if (p->fields & MI_WIZ_STATE) { o += snprintf(body + o, sizeof(body) - o, "%s\"state\":%s", sep, p->on ? "true" : "false"); sep = ","; }
    if (p->fields & MI_WIZ_DIMMING) { o += snprintf(body + o, sizeof(body) - o, "%s\"dimming\":%d", sep, p->dimming); sep = ","; }
    if (p->fields & MI_WIZ_RGB) { o += snprintf(body + o, sizeof(body) - o, "%s\"r\":%u,\"g\":%u,\"b\":%u", sep, p->r, p->g, p->b); sep = ","; }
    if (p->fields & MI_WIZ_TEMP) { o += snprintf(body + o, sizeof(body) - o, "%s\"temp\":%d", sep, p->temp); sep = ","; }
    if (p->fields & MI_WIZ_SCENE) { o += snprintf(body + o, sizeof(body) - o, "%s\"sceneId\":%d", sep, p->scene); sep = ","; }
    snprintf(body + o, sizeof(body) - o, "}}");

    mi_lan_net_t net;
    if (!station(&net)) return;
    uint32_t ips[MI_WIZ_MAX];
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int n = s_count;
    for (int i = 0; i < n; i++) ips[i] = s_bulbs[i].ip;
    xSemaphoreGive(s_mu);

    int ok = 0;
    for (int i = 0; i < n; i++) {
        const char *err;
        if (mi_lan_exchange(&net, ips[i], false, WIZ_PORT, (const uint8_t *)body, strlen(body), SET_TIMEOUT_MS,
                            s_replies, 1, &err) == 1) {
            ok++;
        }
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        bulb_t *b = &s_bulbs[i];
        if (p->fields & MI_WIZ_STATE) b->on = p->on;
        if (p->fields & MI_WIZ_DIMMING) b->dimming = p->dimming;
        if (p->fields & MI_WIZ_RGB) { b->r = p->r; b->g = p->g; b->b = p->b; b->temp = 0; b->scene = 0; }
        if (p->fields & MI_WIZ_TEMP) { b->temp = p->temp; b->scene = 0; }
        if (p->fields & MI_WIZ_SCENE) { b->scene = p->scene; b->temp = 0; }
        if (p->fields & (MI_WIZ_RGB | MI_WIZ_TEMP | MI_WIZ_SCENE)) b->on = true;
    }
    s_version++;
    xSemaphoreGive(s_mu);
    ESP_LOGD(TAG, "setPilot a %d/%d focos", ok, n);
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            xSemaphoreTake(s_mu, portMAX_DELAY);
            bool refresh = s_want_refresh;
            bool have = s_have_pending;
            mi_wiz_pilot_t p = s_pending;
            s_want_refresh = false;
            s_have_pending = false;
            if (refresh) { s_searching = true; s_version++; }
            xSemaphoreGive(s_mu);
            if (!refresh && !have) break;
            if (refresh) {
                discover();
                xSemaphoreTake(s_mu, portMAX_DELAY);
                s_searching = false;
                s_version++;
                xSemaphoreGive(s_mu);
            }
            if (have) {
                send_pilot(&p);
                vTaskDelay(pdMS_TO_TICKS(MIN_GAP_MS));
            }
        }
    }
}

void mi_home_wiz_start(void)
{
    if (s_task) return;
    s_mu = xSemaphoreCreateMutex();
    s_replies = heap_caps_calloc(MI_LAN_MAX_REPLIES, sizeof(mi_lan_reply_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mu || !s_replies
        || xTaskCreatePinnedToCoreWithCaps(worker, "mi_home", 6 * 1024, NULL, 3, &s_task, tskNO_AFFINITY,
                                           MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no se pudo iniciar");
        s_task = NULL;
    }
}

void mi_home_wiz_refresh(void)
{
    if (!s_task) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_want_refresh = true;
    xSemaphoreGive(s_mu);
    xTaskNotifyGive(s_task);
}

void mi_home_wiz_set(const mi_wiz_pilot_t *p)
{
    if (!s_task) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_have_pending) {
        /* Juntar con lo que aún no salió: el brillo y el color pueden ir juntos. */
        mi_wiz_pilot_t m = s_pending;
        if (p->fields & (MI_WIZ_RGB | MI_WIZ_TEMP | MI_WIZ_SCENE)) m.fields &= ~(MI_WIZ_RGB | MI_WIZ_TEMP | MI_WIZ_SCENE);
        m.fields |= p->fields;
        if (p->fields & MI_WIZ_STATE) m.on = p->on;
        if (p->fields & MI_WIZ_DIMMING) m.dimming = p->dimming;
        if (p->fields & MI_WIZ_RGB) { m.r = p->r; m.g = p->g; m.b = p->b; }
        if (p->fields & MI_WIZ_TEMP) m.temp = p->temp;
        if (p->fields & MI_WIZ_SCENE) m.scene = p->scene;
        s_pending = m;
    } else {
        s_pending = *p;
    }
    s_have_pending = true;
    xSemaphoreGive(s_mu);
    xTaskNotifyGive(s_task);
}

/* Blanco por temperatura, aproximado para pintar el botón. */
static void kelvin_rgb(int k, uint8_t *r, uint8_t *g, uint8_t *b)
{
    float t = (k - 2200) / 4300.0f;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    *r = 255;
    *g = (uint8_t)(170 + 75 * t);
    *b = (uint8_t)(90 + 165 * t);
}

uint32_t mi_home_wiz_view(mi_wiz_view_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_mu) return 0;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    out->count = s_count;
    out->searching = s_searching;
    for (int i = 0; i < s_count; i++) out->on |= s_bulbs[i].on;
    if (s_count) {
        const bulb_t *b = &s_bulbs[0];
        out->dimming = b->dimming;
        out->scene = b->scene;
        if (b->r || b->g || b->b) {
            out->r = b->r; out->g = b->g; out->b = b->b;
        } else {
            out->white = true;
            kelvin_rgb(b->temp ? b->temp : 2700, &out->r, &out->g, &out->b);
        }
    }
    uint32_t v = s_version;
    xSemaphoreGive(s_mu);
    return v;
}

#else
void mi_home_wiz_start(void) {}
void mi_home_wiz_refresh(void) {}
void mi_home_wiz_set(const mi_wiz_pilot_t *p) { (void)p; }
uint32_t mi_home_wiz_view(mi_wiz_view_t *out) { memset(out, 0, sizeof(*out)); return 0; }
#endif
