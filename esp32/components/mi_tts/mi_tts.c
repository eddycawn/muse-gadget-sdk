/*
 * mi-gadget: voz de las respuestas con un servidor TTS local (mi_tts.h).
 *
 * Una tarea por respuesta, con su stack en PSRAM, hace POST del texto al
 * servidor y deja el MP3 en un stream buffer (PSRAM) que el bucle de la sesión
 * vacía con mi_tts_read(). El token y la URL no se escriben en el log.
 */

#include "mi_tts.h"

#include "sdkconfig.h"

#if CONFIG_MI_TTS_ENABLE

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static const char *TAG = "mi_tts";

#define SB_BYTES (96 * 1024)     /* ~16 s de MP3 a 48 kbps: el decodificador va más rápido */
#define CHUNK 2048
#define STACK_BYTES (12 * 1024) /* el handshake TLS (mbedTLS) necesita más que HTTP plano */
#define MAX_TEXT (4 * 1024)      /* el servidor recorta a 4000 caracteres igual */

struct mi_tts_job {
    StreamBufferHandle_t sb;
    StaticStreamBuffer_t sb_struct;
    uint8_t *sb_storage;
    char *text;
    size_t len;
    atomic_bool abort;
    atomic_int state;            /* mi_tts_state_t de la descarga */
    atomic_int refs;             /* la tarea y quien lo pidió */
};

static void job_free(mi_tts_job_t *j)
{
    if (j->sb) {
        vStreamBufferDelete(j->sb);
    }
    heap_caps_free(j->sb_storage);
    heap_caps_free(j->text);
    heap_caps_free(j);
}

static void job_unref(mi_tts_job_t *j)
{
    if (atomic_fetch_sub(&j->refs, 1) == 1) {
        job_free(j);
    }
}

bool mi_tts_enabled(void)
{
    return CONFIG_MI_TTS_URL[0] != '\0';
}

/* Entrega un bloque al stream buffer, esperando a que el decodificador haga
 * sitio. false si cancelaron el trabajo. */
static bool push(mi_tts_job_t *j, const uint8_t *data, size_t len)
{
    while (len) {
        if (atomic_load(&j->abort)) {
            return false;
        }
        size_t n = xStreamBufferSend(j->sb, data, len, pdMS_TO_TICKS(50));
        data += n;
        len -= n;
    }
    return true;
}

static void worker(void *arg)
{
    mi_tts_job_t *j = arg;
    mi_tts_state_t result = MI_TTS_FAILED;
    int64_t t0 = esp_timer_get_time();
    size_t got = 0;
    int status = 0;
    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    char url[256];
    int n = snprintf(url, sizeof(url), "%s?voice=%s", CONFIG_MI_TTS_URL, CONFIG_MI_TTS_VOICE);
    esp_http_client_handle_t c = NULL;
    if (buf && n > 0 && n < (int)sizeof(url)) {
        esp_http_client_config_t cfg = {
            .url = url,
            .method = HTTP_METHOD_POST,
            .timeout_ms = CONFIG_MI_TTS_TIMEOUT_MS,
            .buffer_size = CHUNK,
            .disable_auto_redirect = true,
            /* https:// (p. ej. el Worker de Cloudflare): se valida con el
             * paquete de CAs de ESP-IDF; http:// lo ignora. */
            .crt_bundle_attach = esp_crt_bundle_attach,
        };
        c = esp_http_client_init(&cfg);
    }
    if (c) {
        esp_http_client_set_header(c, "Content-Type", "text/plain; charset=utf-8");
        if (CONFIG_MI_TTS_TOKEN[0]) {
            esp_http_client_set_header(c, "X-TTS-Token", CONFIG_MI_TTS_TOKEN);
        }
        esp_err_t err = esp_http_client_open(c, (int)j->len);
        if (err == ESP_OK && esp_http_client_write(c, j->text, (int)j->len) == (int)j->len &&
            esp_http_client_fetch_headers(c) >= 0) {
            status = esp_http_client_get_status_code(c);
            if (status == 200) {
                for (;;) {
                    int r = esp_http_client_read(c, (char *)buf, CHUNK);
                    if (r > 0) {
                        if (!push(j, buf, (size_t)r)) {
                            break;   /* cancelado: nadie va a escucharlo */
                        }
                        got += (size_t)r;
                    } else if (r == 0 && esp_http_client_is_complete_data_received(c)) {
                        result = got ? MI_TTS_DONE : MI_TTS_FAILED;
                        break;
                    } else {
                        break;       /* error o el servidor cortó el stream */
                    }
                }
            }
        } else if (err != ESP_OK) {
            ESP_LOGW(TAG, "no se pudo conectar al servidor: %s", esp_err_to_name(err));
        }
        esp_http_client_cleanup(c);
    }
    heap_caps_free(buf);
    if (atomic_load(&j->abort)) {
        ESP_LOGI(TAG, "cancelado tras %u bytes", (unsigned)got);
    } else if (result == MI_TTS_DONE) {
        ESP_LOGI(TAG, "%u chars -> %u bytes MP3 en %.2fs", (unsigned)j->len, (unsigned)got,
                 (esp_timer_get_time() - t0) / 1e6);
    } else {
        ESP_LOGW(TAG, "falló (HTTP %d, %u bytes): la respuesta queda en texto", status, (unsigned)got);
    }
    atomic_store(&j->state, result);
    job_unref(j);
    vTaskDeleteWithCaps(NULL);
}

mi_tts_job_t *mi_tts_start(const char *text, size_t len)
{
    if (!mi_tts_enabled() || !text || !len) {
        return NULL;
    }
    len = len > MAX_TEXT ? MAX_TEXT : len;
    mi_tts_job_t *j = heap_caps_calloc(1, sizeof(*j), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return NULL;
    }
    j->sb_storage = heap_caps_malloc(SB_BYTES + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    j->text = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j->sb_storage || !j->text) {
        job_free(j);
        return NULL;
    }
    memcpy(j->text, text, len);
    j->len = len;
    j->sb = xStreamBufferCreateStatic(SB_BYTES, 1, j->sb_storage, &j->sb_struct);
    atomic_init(&j->abort, false);
    atomic_init(&j->state, MI_TTS_MORE);
    atomic_init(&j->refs, 2);
    if (xTaskCreatePinnedToCoreWithCaps(worker, "mi_tts", STACK_BYTES, j, 4, NULL, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "sin memoria para la tarea: la respuesta queda en texto");
        job_free(j);
        return NULL;
    }
    return j;
}

size_t mi_tts_read(mi_tts_job_t *j, uint8_t *dst, size_t max, mi_tts_state_t *state)
{
    size_t n = max ? xStreamBufferReceive(j->sb, dst, max, 0) : 0;
    mi_tts_state_t s = atomic_load(&j->state);
    /* DONE solo cuando ya se leyó todo lo que llegó. */
    if (s == MI_TTS_DONE && (n || xStreamBufferBytesAvailable(j->sb))) {
        s = MI_TTS_MORE;
    }
    *state = s;
    return n;
}

void mi_tts_release(mi_tts_job_t *j)
{
    if (!j) {
        return;
    }
    atomic_store(&j->abort, true);
    job_unref(j);
}

#else  /* !CONFIG_MI_TTS_ENABLE */

bool mi_tts_enabled(void)
{
    return false;
}

mi_tts_job_t *mi_tts_start(const char *text, size_t len)
{
    (void)text;
    (void)len;
    return NULL;
}

size_t mi_tts_read(mi_tts_job_t *job, uint8_t *dst, size_t max, mi_tts_state_t *state)
{
    (void)job;
    (void)dst;
    (void)max;
    *state = MI_TTS_FAILED;
    return 0;
}

void mi_tts_release(mi_tts_job_t *job)
{
    (void)job;
}

#endif
