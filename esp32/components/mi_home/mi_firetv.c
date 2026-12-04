// mi-gadget: Fire TV por la red local (API del control remoto de Fire TV,
// skills/gadget-insignia-fire-tv). HTTPS al puerto 8080 con X-Api-Key y el
// token del emparejado; el certificado se valida contra la CA privada de Amazon
// (private/firetv_ca.pem), sin comprobar el nombre (la tele no tiene uno).
// Si 8080 no contesta (tele en reposo), se activa con 8009 y se reintenta.

#include "mi_home.h"

#include <string.h>

#if CONFIG_MI_HOME_ENABLE

#include <stdatomic.h>
#include <stdio.h>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "mi_firetv";

#define API_KEY "0987654321"
#define TIMEOUT_MS 4000
#define WAKE_SETTLE_MS 1500
#define QUEUE_LEN 8

#if MI_HOME_HAS_FIRETV_CA
extern const char firetv_ca_start[] asm("_binary_firetv_ca_pem_start");
#endif

typedef struct {
    char path[96];   /* vacío: solo despertar */
} cmd_t;

static QueueHandle_t s_q;
static TaskHandle_t s_task;
static esp_http_client_handle_t s_c;   /* keep-alive: los botones seguidos no repiten el TLS */
static atomic_int s_state = MI_FIRETV_IDLE;

bool mi_firetv_configured(void)
{
#if MI_HOME_HAS_FIRETV_CA
    return CONFIG_MI_HOME_FIRETV_HOST[0] && CONFIG_MI_HOME_FIRETV_TOKEN[0];
#else
    return false;
#endif
}

static bool wake(void)
{
    char url[64];
    snprintf(url, sizeof(url), "http://%s:8009/apps/FireTVRemote", CONFIG_MI_HOME_FIRETV_HOST);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_err_t err = esp_http_client_perform(c);
    int st = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    /* El 201 llega sin cuerpo completo (ESP_ERR_HTTP_INCOMPLETE_DATA): vale el código. */
    ESP_LOGI(TAG, "despertar: HTTP %d (%s)", st, esp_err_to_name(err));
    return st == 201 || st == 200;
}

static int post(const char *path)
{
#if MI_HOME_HAS_FIRETV_CA
    char url[160];
    snprintf(url, sizeof(url), "https://%s:8080%s", CONFIG_MI_HOME_FIRETV_HOST, path);
    if (!s_c) {
        esp_http_client_config_t cfg = {
            .url = url,
            .method = HTTP_METHOD_POST,
            .timeout_ms = TIMEOUT_MS,
            .disable_auto_redirect = true,
            .cert_pem = firetv_ca_start,
            .skip_cert_common_name_check = true,
            .keep_alive_enable = true,
        };
        s_c = esp_http_client_init(&cfg);
        if (!s_c) return -1;
        esp_http_client_set_header(s_c, "X-Api-Key", API_KEY);
        esp_http_client_set_header(s_c, "X-Client-Token", CONFIG_MI_HOME_FIRETV_TOKEN);
        esp_http_client_set_header(s_c, "Content-Type", "application/json");
    } else {
        esp_http_client_set_url(s_c, url);
    }
    esp_http_client_set_method(s_c, HTTP_METHOD_POST);
    esp_err_t err = esp_http_client_perform(s_c);
    if (err != ESP_OK) {
        esp_http_client_close(s_c);
        return -1;
    }
    return esp_http_client_get_status_code(s_c);
#else
    (void)path;
    return -1;
#endif
}

static void worker(void *arg)
{
    (void)arg;
    cmd_t cmd;
    for (;;) {
        xQueueReceive(s_q, &cmd, portMAX_DELAY);
        atomic_store(&s_state, MI_FIRETV_BUSY);
        bool ok;
        if (!cmd.path[0]) {
            ok = wake();
        } else {
            int st = post(cmd.path);
            if (st < 0) {
                st = post(cmd.path);   /* la conexión guardada pudo haberse cerrado: una nueva */
            }
            if (st < 0) {
                /* 8080 cerrado: la tele duerme o el control no está activo. */
                if (wake()) {
                    vTaskDelay(pdMS_TO_TICKS(WAKE_SETTLE_MS));
                    st = post(cmd.path);
                }
            }
            ok = st >= 200 && st < 300;
            if (!ok) ESP_LOGW(TAG, "%s: HTTP %d", cmd.path, st);
        }
        atomic_store(&s_state, ok ? MI_FIRETV_OK : MI_FIRETV_FAILED);
    }
}

void mi_firetv_start(void)
{
    if (s_task || !mi_firetv_configured()) return;
    s_q = xQueueCreate(QUEUE_LEN, sizeof(cmd_t));
    if (!s_q || xTaskCreatePinnedToCoreWithCaps(worker, "mi_firetv", 12 * 1024, NULL, 3, &s_task, tskNO_AFFINITY,
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "no se pudo iniciar");
        s_task = NULL;
    }
}

static void enqueue(const char *path)
{
    if (!s_task) return;
    cmd_t c;
    strlcpy(c.path, path, sizeof(c.path));
    if (xQueueSend(s_q, &c, 0) == pdTRUE) {
        atomic_store(&s_state, MI_FIRETV_BUSY);
    }
}

void mi_firetv_wake(void)
{
    enqueue("");
}

void mi_firetv_key(const char *action)
{
    char p[96];
    snprintf(p, sizeof(p), "/v1/FireTV?action=%s", action);
    enqueue(p);
}

void mi_firetv_media(const char *action)
{
    char p[96];
    snprintf(p, sizeof(p), "/v1/media?action=%s", action);
    enqueue(p);
}

void mi_firetv_app(const char *app_id)
{
    char p[96];
    snprintf(p, sizeof(p), "/v1/FireTV/app/%s", app_id);
    enqueue(p);
}

mi_firetv_state_t mi_firetv_state(void)
{
    return (mi_firetv_state_t)atomic_load(&s_state);
}

#else
bool mi_firetv_configured(void) { return false; }
void mi_firetv_start(void) {}
void mi_firetv_wake(void) {}
void mi_firetv_key(const char *action) { (void)action; }
void mi_firetv_media(const char *action) { (void)action; }
void mi_firetv_app(const char *app_id) { (void)app_id; }
mi_firetv_state_t mi_firetv_state(void) { return MI_FIRETV_IDLE; }
#endif
