// mi-gadget: enchufes y barra de Tuya a través del Worker (/tuya/state, /tuya/set).
// Las claves de Tuya nunca llegan a la placa: solo el token del Worker.
// Una tarea propia: lee el estado al pedírselo y manda los cambios en orden.

#include "mi_home.h"

#include <string.h>

#if CONFIG_MI_HOME_ENABLE

#include <stdio.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "mi_tuya";

#define BODY_MAX 4096
#define QUEUE_MAX 6
#define HTTP_TIMEOUT_MS 8000
#define REREAD_MS 1500          /* la nube tarda en reflejar el cambio */

#ifdef CONFIG_MI_TTS_TOKEN
#define WORKER_TOKEN CONFIG_MI_TTS_TOKEN
#else
#define WORKER_TOKEN ""
#endif

typedef struct {
    char k[16];
    char body[96];
} job_t;

static SemaphoreHandle_t s_mu;
static TaskHandle_t s_task;
static mi_tuya_view_t s_view;
static uint32_t s_version;
static bool s_want_refresh;
static job_t s_queue[QUEUE_MAX];
static int s_qlen;
static char *s_buf;   /* PSRAM */

/* Devuelve el código HTTP (o -1) y deja la respuesta en s_buf. */
static int http(const char *path, const char *post)
{
    char url[160];
    snprintf(url, sizeof(url), "%s%s", CONFIG_MI_HOME_TUYA_URL, path);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    esp_http_client_set_header(c, "X-TTS-Token", WORKER_TOKEN);
    int len = post ? (int)strlen(post) : 0;
    if (post) esp_http_client_set_header(c, "Content-Type", "application/json");
    int status = -1;
    size_t got = 0;
    if (esp_http_client_open(c, len) == ESP_OK && (!post || esp_http_client_write(c, post, len) == len) &&
        esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        for (;;) {
            int r = esp_http_client_read(c, s_buf + got, BODY_MAX - 1 - got);
            if (r <= 0) break;
            got += (size_t)r;
            if (got >= BODY_MAX - 1) break;
        }
    }
    s_buf[got] = 0;
    esp_http_client_cleanup(c);
    return status;
}

static void copy_str(char *dst, size_t n, const cJSON *v)
{
    dst[0] = 0;
    if (cJSON_IsString(v)) {
        strncpy(dst, v->valuestring, n - 1);
        dst[n - 1] = 0;
    }
}

static int num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : 0;
}

static void read_state(void)
{
    int st = http("/tuya/state", NULL);
    cJSON *root = st == 200 ? cJSON_Parse(s_buf) : NULL;
    const cJSON *arr = root ? cJSON_GetObjectItem(root, "items") : NULL;
    mi_tuya_item_t *items = heap_caps_calloc(MI_TUYA_MAX, sizeof(*items), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int n = 0;
    if (items && cJSON_IsArray(arr)) {
        const cJSON *it;
        cJSON_ArrayForEach(it, arr) {
            if (n >= MI_TUYA_MAX) break;
            mi_tuya_item_t *d = &items[n];
            copy_str(d->k, sizeof(d->k), cJSON_GetObjectItem(it, "k"));
            copy_str(d->label, sizeof(d->label), cJSON_GetObjectItem(it, "label"));
            if (!d->k[0]) continue;
            const cJSON *kind = cJSON_GetObjectItem(it, "kind");
            d->light = cJSON_IsString(kind) && strcmp(kind->valuestring, "light") == 0;
            d->online = cJSON_IsTrue(cJSON_GetObjectItem(it, "online"));
            d->on = cJSON_IsTrue(cJSON_GetObjectItem(it, "on"));
            d->sync = cJSON_IsTrue(cJSON_GetObjectItem(it, "sync"));
            d->h = num(it, "h");
            d->s = num(it, "s");
            d->v = num(it, "v");
            n++;
        }
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_view.loading = false;
    s_view.error = !(root && cJSON_IsArray(arr));
    if (items && !s_view.error) {
        /* Lo que sigue en la cola manda: no pisar el cambio que aún no sale. */
        for (int i = 0; i < n; i++) {
            for (int q = 0; q < s_qlen; q++) {
                if (strcmp(s_queue[q].k, items[i].k) == 0) {
                    for (int o = 0; o < s_view.count; o++) {
                        if (strcmp(s_view.items[o].k, items[i].k) == 0) items[i] = s_view.items[o];
                    }
                }
            }
        }
        memcpy(s_view.items, items, sizeof(*items) * n);
        s_view.count = n;
    }
    s_version++;
    xSemaphoreGive(s_mu);
    if (!root || st != 200) ESP_LOGW(TAG, "estado: HTTP %d", st);
    cJSON_Delete(root);
    heap_caps_free(items);
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            job_t job;
            bool have = false, refresh;
            xSemaphoreTake(s_mu, portMAX_DELAY);
            if (s_qlen) {
                job = s_queue[0];
                memmove(&s_queue[0], &s_queue[1], sizeof(job_t) * (s_qlen - 1));
                s_qlen--;
                have = true;
            }
            refresh = s_want_refresh;
            if (!have) s_want_refresh = false;
            if (refresh && !have) {
                s_view.loading = true;
                s_version++;
            }
            xSemaphoreGive(s_mu);
            if (have) {
                int st = http("/tuya/set", job.body);
                if (st != 200) ESP_LOGW(TAG, "%s: HTTP %d %s", job.k, st, s_buf);
                xSemaphoreTake(s_mu, portMAX_DELAY);
                bool more = s_qlen > 0;
                for (int i = 0; i < s_view.count; i++) {
                    if (strcmp(s_view.items[i].k, job.k) == 0) s_view.items[i].busy = false;
                }
                s_version++;
                if (!more) s_want_refresh = true;
                xSemaphoreGive(s_mu);
                if (!more) vTaskDelay(pdMS_TO_TICKS(REREAD_MS));
                continue;
            }
            if (!refresh) break;
            read_state();
        }
    }
}

void mi_home_tuya_start(void)
{
    if (s_task || !CONFIG_MI_HOME_TUYA_URL[0]) return;
    s_mu = xSemaphoreCreateMutex();
    s_buf = heap_caps_malloc(BODY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* TLS (mbedTLS) necesita pila: 12 KB, como mi_tts. */
    if (!s_mu || !s_buf ||
        xTaskCreatePinnedToCoreWithCaps(worker, "mi_tuya", 12 * 1024, NULL, 3, &s_task, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no se pudo iniciar");
        s_task = NULL;
    }
}

void mi_home_tuya_refresh(void)
{
    if (!s_task) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_want_refresh = true;
    xSemaphoreGive(s_mu);
    xTaskNotifyGive(s_task);
}

/* Encola un cambio (reemplaza uno pendiente del mismo equipo) y actualiza la vista ya. */
static void enqueue_ex(const char *k, const char *body, void (*apply)(mi_tuya_item_t *, const int *),
                       const int *args, bool dedup)
{
    if (!s_task) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int q = s_qlen;
    if (dedup) {
        /* Un cambio de estado pendiente del mismo equipo se reemplaza: el último gana. */
        q = 0;
        while (q < s_qlen && strcmp(s_queue[q].k, k) != 0) q++;
    }
    if (q == s_qlen && s_qlen < QUEUE_MAX) s_qlen++;
    if (q < s_qlen) {
        strncpy(s_queue[q].k, k, sizeof(s_queue[q].k) - 1);
        s_queue[q].k[sizeof(s_queue[q].k) - 1] = 0;
        strncpy(s_queue[q].body, body, sizeof(s_queue[q].body) - 1);
        s_queue[q].body[sizeof(s_queue[q].body) - 1] = 0;
        for (int i = 0; i < s_view.count; i++) {
            if (strcmp(s_view.items[i].k, k) == 0) {
                apply(&s_view.items[i], args);
                s_view.items[i].busy = true;
            }
        }
        s_version++;
    }
    xSemaphoreGive(s_mu);
    xTaskNotifyGive(s_task);
}

static void enqueue(const char *k, const char *body, void (*apply)(mi_tuya_item_t *, const int *), const int *args)
{
    enqueue_ex(k, body, apply, args, true);
}

static void apply_on(mi_tuya_item_t *it, const int *a) { it->on = a[0]; }
static void apply_sync(mi_tuya_item_t *it, const int *a) { it->sync = a[0]; if (a[0]) it->on = true; }
static void apply_colour(mi_tuya_item_t *it, const int *a)
{
    it->h = a[0]; it->s = a[1]; it->v = a[2]; it->sync = false; it->on = true;
}

void mi_home_tuya_set_on(const char *k, bool on)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"k\":\"%s\",\"on\":%s}", k, on ? "true" : "false");
    int a[1] = { on };
    enqueue(k, body, apply_on, a);
}

void mi_home_tuya_set_sync(const char *k, bool sync)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"k\":\"%s\",\"sync\":%s}", k, sync ? "true" : "false");
    int a[1] = { sync };
    enqueue(k, body, apply_sync, a);
}

void mi_home_tuya_set_colour(const char *k, int h, int s, int v)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"k\":\"%s\",\"h\":%d,\"s\":%d,\"v\":%d}", k, h, s, v);
    int a[3] = { h, s, v };
    enqueue(k, body, apply_colour, a);
}

static void apply_none(mi_tuya_item_t *it, const int *a) { (void)it; (void)a; }

void mi_home_tuya_press(const char *k)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"k\":\"%s\",\"press\":true}", k);
    enqueue_ex(k, body, apply_none, NULL, false);   /* botón: cada toque cuenta (volumen x3) */
}

uint32_t mi_home_tuya_view(mi_tuya_view_t *out)
{
    if (!s_mu) {
        memset(out, 0, sizeof(*out));
        return 0;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    *out = s_view;
    uint32_t v = s_version;
    xSemaphoreGive(s_mu);
    return v;
}

#else
void mi_home_tuya_start(void) {}
void mi_home_tuya_refresh(void) {}
void mi_home_tuya_set_on(const char *k, bool on) { (void)k; (void)on; }
void mi_home_tuya_set_sync(const char *k, bool sync) { (void)k; (void)sync; }
void mi_home_tuya_set_colour(const char *k, int h, int s, int v) { (void)k; (void)h; (void)s; (void)v; }
void mi_home_tuya_press(const char *k) { (void)k; }
uint32_t mi_home_tuya_view(mi_tuya_view_t *out) { memset(out, 0, sizeof(*out)); return 0; }
#endif
