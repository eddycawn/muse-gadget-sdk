// mi-gadget: página "Hoy", justo a la derecha de Koko. Arriba la fecha y el
// clima (Worker /clima, Open-Meteo); abajo el resumen que arma Muse: reuniones,
// paquetes y pendientes. El resumen se pide con un turno de texto (no se habla)
// y la respuesta se lee del eco "@chat" de la sesión (mi_today_chat_event).
// El resumen se pide solo una vez al día, desde las 7:00 (o al prender la placa
// después), y cuando tocas ↻; se guarda en NVS para que un reinicio no lo repita.
// El clima se refresca cada 30 min y de ahí sale la fecha y hora local.
// Textos sin acentos: las Montserrat de LVGL solo traen ASCII.

#include "mi_home.h"

#include <string.h>

#if CONFIG_MI_HOME_ENABLE

#include <stdio.h>
#include <stdlib.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "mi_today";

#define REPLY_MAX 3072
#define WX_BODY_MAX 512
#define TICK_MS 400
#define WX_EVERY_US (30LL * 60 * 1000000)
#define DAILY_MS 60000                    /* revisa si toca el resumen de la mañana */
#define MORNING_MIN (7 * 60)              /* desde las 7:00, hora local */
#define SUMMARY_TIMEOUT_US (120LL * 1000000)
#define DAILY_RETRY_US (5LL * 60 * 1000000)   /* si falló (p. ej. una nota de voz), en 5 min */
#define NVS_NS "mi_today"

#ifdef CONFIG_MI_TTS_TOKEN
#define WORKER_TOKEN CONFIG_MI_TTS_TOKEN
#else
#define WORKER_TOKEN ""
#endif

static const char PROMPT[] =
    "[Pantalla Hoy de mi gadget] Dame mi resumen de hoy para una pantalla pequena. "
    "Revisa mi calendario y mi correo si tienes acceso. Responde solo con estas tres secciones, "
    "sin markdown ni emojis, maximo 3 renglones cortos cada una:\n"
    "REUNIONES: las de hoy con hora\n"
    "PAQUETES: envios por llegar\n"
    "IMPORTANTE: pendientes o avisos de hoy\n"
    "Si no tienes acceso a algo, escribe 'sin acceso'.";

static const char *const SECTIONS[] = { "REUNIONES:", "PAQUETES:", "IMPORTANTE:" };
static const char *const TITLES[] = { "Reuniones", "Paquetes", "Importante" };

/* ---- Estado compartido (s_mu) ------------------------------------------------ */
static SemaphoreHandle_t s_mu;
static char *s_reply;            /* PSRAM: lo que va llegando de Muse */
static size_t s_reply_len;
static bool s_mine, s_busy;      /* el turno de texto en curso es nuestro */
static char s_error[48];
static uint32_t s_version;       /* sube con cada cambio que la UI debe pintar */
static int64_t s_asked_us;
static char s_done_day[12];      /* AAAA-MM-DD del último resumen completo */
static char s_done_hhmm[6];      /* hora local en que llegó */
static char s_asked_day[12];

typedef struct {
    bool ok;
    char fecha[24], cielo[24], dia[12];
    int ahora, max, min, lluvia, minuto;
} wx_t;
static wx_t s_wx;
static bool s_wx_busy;
static int64_t s_wx_us;

/* ---- UI (hilo de LVGL) ---------------------------------------------------- */
static void (*s_ask)(char *text);
static lv_obj_t *s_date, *s_temp, *s_sky, *s_range, *s_status, *s_list;
static lv_timer_t *s_tick;
static uint32_t s_seen = UINT32_MAX;

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

/* UTF-8 a ASCII: vocales con acento a su letra, ñ a n, ¿¡ fuera; sin markdown. */
static void to_ascii(char *s)
{
    static const struct { const char *u; char a; } MAP[] = {
        { "á", 'a' }, { "é", 'e' }, { "í", 'i' }, { "ó", 'o' }, { "ú", 'u' }, { "ü", 'u' }, { "ñ", 'n' },
        { "Á", 'A' }, { "É", 'E' }, { "Í", 'I' }, { "Ó", 'O' }, { "Ú", 'U' }, { "Ü", 'U' }, { "Ñ", 'N' },
        { "–", '-' }, { "—", '-' }, { "•", '-' }, { "“", '"' }, { "”", '"' }, { "‘", '\'' }, { "’", '\'' },
    };
    char *o = s;
    for (const char *p = s; *p;) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x80) {
            if (c != '*' && c != '#' && c != '`' && (c >= 0x20 || c == '\n')) *o++ = (char)c;
            p++;
            continue;
        }
        bool hit = false;
        for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
            size_t n = strlen(MAP[i].u);
            if (strncmp(p, MAP[i].u, n) == 0) {
                *o++ = MAP[i].a;
                p += n;
                hit = true;
                break;
            }
        }
        if (!hit) {   /* otro carácter: se salta entero */
            p++;
            while (((unsigned char)*p & 0xC0) == 0x80) p++;
        }
    }
    *o = 0;
}

static void trim(char *s)
{
    char *a = s;
    while (*a == ' ' || *a == '\n' || *a == '-' || *a == ':') a++;
    memmove(s, a, strlen(a) + 1);
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n')) s[--n] = 0;
}

static void add_section(const char *title, const char *body)
{
    lv_obj_t *h = label(s_list, &lv_font_montserrat_14, 0xFFB45A, title);
    lv_obj_set_style_pad_top(h, 6, 0);
    lv_obj_t *b = label(s_list, &lv_font_montserrat_16, 0xFFFFFF, body);
    lv_obj_set_width(b, lv_pct(100));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
}

/* Parte la respuesta en las tres secciones; si no vienen, la muestra entera. */
static void show_reply(char *text)
{
    lv_obj_clean(s_list);
    to_ascii(text);
    const char *at[3];
    bool all = true;
    for (int i = 0; i < 3; i++) {
        at[i] = strstr(text, SECTIONS[i]);
        if (!at[i]) all = false;
    }
    if (!all || !(at[0] < at[1] && at[1] < at[2])) {
        trim(text);
        add_section("Muse", text[0] ? text : "Sin respuesta");
        return;
    }
    for (int i = 0; i < 3; i++) {
        const char *from = at[i] + strlen(SECTIONS[i]);
        size_t n = (i < 2 ? (size_t)(at[i + 1] - from) : strlen(from));
        char body[640];
        if (n >= sizeof(body)) n = sizeof(body) - 1;
        memcpy(body, from, n);
        body[n] = 0;
        trim(body);
        add_section(TITLES[i], body[0] ? body : "Nada");
    }
}

/* ---- Clima (tarea de un solo uso) ------------------------------------------ */
static void wx_task(void *arg)
{
    (void)arg;
    char url[160];
    snprintf(url, sizeof(url), "%s/clima", CONFIG_MI_HOME_TUYA_URL);
    char *buf = heap_caps_malloc(WX_BODY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    wx_t wx = { 0 };
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .disable_auto_redirect = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = buf ? esp_http_client_init(&cfg) : NULL;
    if (c) {
        esp_http_client_set_header(c, "X-TTS-Token", WORKER_TOKEN);
        size_t got = 0;
        if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0 &&
            esp_http_client_get_status_code(c) == 200) {
            for (int r; got < WX_BODY_MAX - 1 && (r = esp_http_client_read(c, buf + got, WX_BODY_MAX - 1 - got)) > 0;) {
                got += (size_t)r;
            }
        }
        buf[got] = 0;
        esp_http_client_cleanup(c);
        cJSON *j = got ? cJSON_Parse(buf) : NULL;
        if (j) {
            const char *f = cJSON_GetStringValue(cJSON_GetObjectItem(j, "fecha"));
            const char *k = cJSON_GetStringValue(cJSON_GetObjectItem(j, "cielo"));
            strlcpy(wx.fecha, f ? f : "", sizeof(wx.fecha));
            strlcpy(wx.cielo, k ? k : "", sizeof(wx.cielo));
            wx.ahora = cJSON_GetObjectItem(j, "ahora") ? cJSON_GetObjectItem(j, "ahora")->valueint : 0;
            wx.max = cJSON_GetObjectItem(j, "max") ? cJSON_GetObjectItem(j, "max")->valueint : 0;
            wx.min = cJSON_GetObjectItem(j, "min") ? cJSON_GetObjectItem(j, "min")->valueint : 0;
            wx.lluvia = cJSON_GetObjectItem(j, "lluvia") ? cJSON_GetObjectItem(j, "lluvia")->valueint : 0;
            const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(j, "dia"));
            strlcpy(wx.dia, d ? d : "", sizeof(wx.dia));
            wx.minuto = cJSON_GetObjectItem(j, "minuto") ? cJSON_GetObjectItem(j, "minuto")->valueint : -1;
            wx.ok = f != NULL;
            cJSON_Delete(j);
        }
    }
    free(buf);
    if (!wx.ok) ESP_LOGW(TAG, "clima: sin datos");
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (wx.ok) {
        s_wx = wx;
        s_wx_us = esp_timer_get_time();
    }
    s_wx_busy = false;
    s_version++;
    xSemaphoreGive(s_mu);
    vTaskDeleteWithCaps(NULL);
}

static void fetch_weather(void)
{
    if (!CONFIG_MI_HOME_TUYA_URL[0]) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool go = !s_wx_busy;
    s_wx_busy = true;
    xSemaphoreGive(s_mu);
    if (go && xTaskCreatePinnedToCoreWithCaps(wx_task, "mi_today_wx", 12 * 1024, NULL, 3, NULL, tskNO_AFFINITY,
                                              MALLOC_CAP_SPIRAM) != pdPASS) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        s_wx_busy = false;
        xSemaphoreGive(s_mu);
    }
}

/* ---- Hora local (la del último clima más lo que ha pasado) ------------------------- */
static bool s_save;

/* Con s_mu tomado. Minutos desde la medianoche local, o -1 si aún no hay clima. */
static int local_minute(void)
{
    if (!s_wx.ok || s_wx.minuto < 0) return -1;
    return s_wx.minuto + (int)((esp_timer_get_time() - s_wx_us) / 60000000LL);
}

static void local_hhmm(char out[6])
{
    int m = local_minute();
    if (m < 0) {
        out[0] = 0;
        return;
    }
    m %= 24 * 60;
    snprintf(out, 6, "%02d:%02d", m / 60, m % 60);
}

static void save_summary(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    nvs_set_str(h, "day", s_done_day);
    nvs_set_str(h, "hhmm", s_done_hhmm);
    nvs_set_str(h, "txt", s_reply);
    xSemaphoreGive(s_mu);
    nvs_commit(h);
    nvs_close(h);
}

static void load_summary(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_done_day);
    nvs_get_str(h, "day", s_done_day, &n);
    n = sizeof(s_done_hhmm);
    nvs_get_str(h, "hhmm", s_done_hhmm, &n);
    n = REPLY_MAX;
    if (nvs_get_str(h, "txt", s_reply, &n) == ESP_OK) s_reply_len = strlen(s_reply);
    nvs_close(h);
}

/* ---- Resumen de Muse ----------------------------------------------------------- */
static void ask_summary(void)
{
    if (!s_ask) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_busy) {
        xSemaphoreGive(s_mu);
        return;
    }
    s_busy = s_mine = true;
    s_reply_len = 0;
    s_reply[0] = 0;
    s_error[0] = 0;
    s_asked_us = esp_timer_get_time();
    strlcpy(s_asked_day, s_wx.dia, sizeof(s_asked_day));
    s_version++;
    xSemaphoreGive(s_mu);
    char *p = strdup(PROMPT);
    if (p) {
        s_ask(p);   /* la libera */
    }
}

void mi_today_chat_event(const char *type, const char *text)
{
    if (!s_mu) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_mine) {
        if (!strcmp(type, "text") && text) {
            size_t n = strlen(text);
            if (s_reply_len + n >= REPLY_MAX) n = REPLY_MAX - 1 - s_reply_len;
            memcpy(s_reply + s_reply_len, text, n);
            s_reply_len += n;
            s_reply[s_reply_len] = 0;
            s_version++;
        } else if (!strcmp(type, "final") && text) {
            /* El texto completo del mensaje cuando las piezas no cuadraron. */
            strlcpy(s_reply, text, REPLY_MAX);
            s_reply_len = strlen(s_reply);
            s_version++;
        } else if (!strcmp(type, "done") || !strcmp(type, "error")) {
            s_mine = s_busy = false;
            if (!strcmp(type, "error")) {
                strlcpy(s_error, text && !strncmp(text, "BUSY", 4) ? "ocupado, toca de nuevo" : text ? text : "error",
                        sizeof(s_error));
            } else if (s_reply_len) {
                strlcpy(s_done_day, s_asked_day, sizeof(s_done_day));
                local_hhmm(s_done_hhmm);
                s_save = true;   /* NVS desde la tarea de LVGL, no desde la de la sesión */
            }
            s_version++;
        }
    }
    xSemaphoreGive(s_mu);
}

/* ---- Pintar ---------------------------------------------------------------- */
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_busy && now - s_asked_us > SUMMARY_TIMEOUT_US) {   /* no llegó el "done" */
        s_busy = s_mine = false;
        strlcpy(s_error, "sin respuesta", sizeof(s_error));
        s_version++;
    }
    if (s_version == s_seen) {
        xSemaphoreGive(s_mu);
        return;
    }
    s_seen = s_version;
    wx_t wx = s_wx;
    bool busy = s_busy;
    char err[sizeof(s_error)];
    strlcpy(err, s_error, sizeof(err));
    char *reply = s_reply_len ? strdup(s_reply) : NULL;
    char hhmm[sizeof(s_done_hhmm)];
    strlcpy(hhmm, s_done_hhmm, sizeof(hhmm));
    bool today = s_done_day[0] && !strcmp(s_done_day, s_wx.dia);
    xSemaphoreGive(s_mu);

    if (wx.ok) {
        lv_label_set_text(s_date, wx.fecha);
        lv_label_set_text_fmt(s_temp, "%d C", wx.ahora);
        lv_label_set_text(s_sky, wx.cielo);
        lv_label_set_text_fmt(s_range, "Max %d   Min %d   Lluvia %d%%", wx.max, wx.min, wx.lluvia);
    }
    if (busy) {
        lv_label_set_text(s_status, "Preguntando a Muse...");
    } else if (err[0]) {
        lv_label_set_text_fmt(s_status, "Muse: %s", err);
    } else if (hhmm[0]) {
        lv_label_set_text_fmt(s_status, today || !wx.ok ? "Resumen de las %s" : "Resumen de ayer %s", hhmm);
    }
    if (reply) {
        show_reply(reply);
        free(reply);
    }
}

/* Siempre activo (cada minuto): clima cada 30 min y el resumen de la mañana una vez al día. */
static void daily_cb(lv_timer_t *t)
{
    (void)t;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int m = local_minute();
    bool wx = !s_wx_us || now - s_wx_us > WX_EVERY_US || m >= 24 * 60;   /* pasó la medianoche: otro día */
    bool due = m >= MORNING_MIN && m < 24 * 60 && s_wx.dia[0] && strcmp(s_done_day, s_wx.dia) != 0 && !s_busy &&
               (!s_asked_us || now - s_asked_us > DAILY_RETRY_US);
    bool save = s_save;
    s_save = false;
    xSemaphoreGive(s_mu);
    if (save) save_summary();
    if (wx) fetch_weather();
    if (due) {
        ESP_LOGI(TAG, "resumen de la manana");
        ask_summary();
    }
}

static void refresh_cb(lv_event_t *e)
{
    (void)e;
    fetch_weather();
    ask_summary();
}

void mi_today_build(lv_obj_t *tile, void (*ask)(char *text))
{
    s_ask = ask;
    s_mu = xSemaphoreCreateMutex();
    s_reply = heap_caps_calloc(1, REPLY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mu || !s_reply) {
        ESP_LOGE(TAG, "sin memoria");
        s_ask = NULL;
        return;
    }

    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);

    s_date = label(tile, &lv_font_montserrat_20, 0xFFFFFF, "Hoy");
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, -176);
    s_temp = label(tile, &lv_font_montserrat_28, 0xFFD27A, "--");
    lv_obj_align(s_temp, LV_ALIGN_CENTER, -64, -132);
    s_sky = label(tile, &lv_font_montserrat_16, 0xC8C8D0, "Clima");
    lv_obj_align(s_sky, LV_ALIGN_CENTER, 52, -132);
    s_range = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "");
    lv_obj_align(s_range, LV_ALIGN_CENTER, 0, -100);

    /* Lista con scroll vertical; los arrastres horizontales siguen yendo al tileview. */
    s_list = lv_obj_create(tile);
    lv_obj_set_size(s_list, 330, 222);
    lv_obj_align(s_list, LV_ALIGN_CENTER, 0, 34);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_all(s_list, 4, 0);
    lv_obj_set_style_pad_row(s_list, 2, 0);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    load_summary();
    add_section("Resumen", "Llega solo en la manana (desde las 7:00) o cuando tocas el boton.");
    s_version++;   /* el guardado, si hay, se pinta al abrir */

    s_status = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "");
    lv_obj_align(s_status, LV_ALIGN_CENTER, -24, 170);
    lv_obj_t *b = lv_button_create(tile);
    lv_obj_set_size(b, 40, 40);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x24242A), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_align(b, LV_ALIGN_CENTER, 96, 170);
    lv_obj_center(label(b, &lv_font_montserrat_16, 0xFFFFFF, LV_SYMBOL_REFRESH));
    lv_obj_add_event_cb(b, refresh_cb, LV_EVENT_CLICKED, NULL);

    s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
    lv_timer_pause(s_tick);
    lv_timer_create(daily_cb, DAILY_MS, NULL);
    ESP_LOGI(TAG, "pagina Hoy lista (resumen guardado: %s)", s_done_day[0] ? s_done_day : "ninguno");
}

void mi_today_set_visible(bool visible)
{
    if (!s_tick) return;
    if (!visible) {
        lv_timer_pause(s_tick);
        return;
    }
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool wx = !s_wx_us || now - s_wx_us > WX_EVERY_US;
    s_seen = UINT32_MAX;   /* repinta al volver */
    xSemaphoreGive(s_mu);
    lv_timer_resume(s_tick);
    if (wx) fetch_weather();   /* el resumen no: solo en la mañana o con el botón */
}

#else
void mi_today_chat_event(const char *type, const char *text) { (void)type; (void)text; }
#endif
