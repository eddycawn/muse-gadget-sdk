// mi-gadget: página "Enchufes", a la derecha de Casa. Botones para cada
// enchufe de Smart Life (Laptop, Ventilador, los de Toma 2, Apagador) y una
// fila para la barra de la tele: encendido, sincronía con la tele y colores.
// La lista viene del Worker (/tuya/state); los nombres no viven en el firmware.
// Textos sin acentos: las Montserrat de LVGL solo traen ASCII.

#include "mi_home.h"

#if CONFIG_MI_HOME_ENABLE

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "mi_plugs_ui";

#define SYNC_MS 200
#define POLL_MS 15000           /* releer mientras la página se ve: cambios desde la app */
#define COLS 3
#define BTN_W 118
#define BTN_H 46
#define MAX_SWITCHES 9

#define C_ON 0xFFD27A
#define C_OFF 0x2A2A30
#define C_DEAD 0x151518

static lv_obj_t *s_status, *s_btn[MAX_SWITCHES], *s_btn_lbl[MAX_SWITCHES];
static lv_obj_t *s_light_lbl, *s_light_row, *s_light_power, *s_light_sync, *s_light_bright;
static lv_timer_t *s_sync, *s_poll;
static uint32_t s_seen = UINT32_MAX;
static mi_tuya_view_t s_view;
static int s_sw_idx[MAX_SWITCHES];   /* botón -> índice en s_view.items */
static int s_light_idx = -1;

typedef struct {
    const char *text;
    uint32_t bg;
    int h, s;
} swatch_t;

static const swatch_t SWATCHES[] = {
    { "", 0xFF2020, 0, 1000 },
    { "", 0x2050FF, 230, 1000 },
    { "", 0xA020FF, 280, 1000 },
};

static void switch_cb(lv_event_t *e)
{
    int b = (int)(intptr_t)lv_event_get_user_data(e);
    int i = s_sw_idx[b];
    if (i < 0 || i >= s_view.count || !s_view.items[i].online) return;
    mi_home_tuya_set_on(s_view.items[i].k, !s_view.items[i].on);
}

static void light_power_cb(lv_event_t *e)
{
    (void)e;
    if (s_light_idx < 0) return;
    const mi_tuya_item_t *it = &s_view.items[s_light_idx];
    mi_home_tuya_set_on(it->k, !it->on);
}

static void light_sync_cb(lv_event_t *e)
{
    (void)e;
    if (s_light_idx < 0) return;
    const mi_tuya_item_t *it = &s_view.items[s_light_idx];
    mi_home_tuya_set_sync(it->k, !(it->on && it->sync));
}

static void swatch_cb(lv_event_t *e)
{
    const swatch_t *sw = lv_event_get_user_data(e);
    if (s_light_idx < 0) return;
    const mi_tuya_item_t *it = &s_view.items[s_light_idx];
    int v = it->v < 100 ? 1000 : it->v;
    mi_home_tuya_set_colour(it->k, sw->h, sw->s, v);
}

/* Brillo de la barra (modo color): v de colour_data, 10-100 % -> 100-1000.
 * Solo estos dos eventos: con LV_EVENT_ALL llegan también los de dibujo. */
static void light_bright_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) return;
    if (s_light_idx < 0) return;
    const mi_tuya_item_t *it = &s_view.items[s_light_idx];
    if (!it->online) return;
    /* Con la tele, mover el brillo la pasa a modo color con ese brillo. */
    mi_home_tuya_set_colour(it->k, it->h, it->s, lv_slider_get_value(s_light_bright) * 10);
}

static void refresh_cb(lv_event_t *e)
{
    (void)e;
    mi_home_tuya_refresh();
}

static lv_obj_t *button(lv_obj_t *parent, int w, int h, uint32_t bg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    return b;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static void paint(lv_obj_t *b, lv_obj_t *l, bool online, bool on, bool busy)
{
    lv_obj_set_style_bg_color(b, lv_color_hex(!online ? C_DEAD : on ? C_ON : C_OFF), 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(!online ? 0x55555C : on ? 0x1A1205 : 0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(b, busy ? LV_OPA_60 : LV_OPA_COVER, 0);
}

static void sync_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t ver = mi_home_tuya_view(&s_view);
    if (ver == s_seen) return;
    s_seen = ver;

    int sw = 0;
    s_light_idx = -1;
    for (int i = 0; i < s_view.count; i++) {
        if (s_view.items[i].light) {
            if (s_light_idx < 0) s_light_idx = i;
        } else if (sw < MAX_SWITCHES) {
            s_sw_idx[sw++] = i;
        }
    }
    int rows = (sw + COLS - 1) / COLS;
    for (int b = 0; b < MAX_SWITCHES; b++) {
        if (b >= sw) {
            lv_obj_add_flag(s_btn[b], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const mi_tuya_item_t *it = &s_view.items[s_sw_idx[b]];
        int row = b / COLS, col = b % COLS;
        int in_row = (row == rows - 1 && sw % COLS) ? sw % COLS : COLS;
        int x = (int)((col - (in_row - 1) / 2.0f) * (BTN_W + 8));
        int y = -108 + row * (BTN_H + 10);
        lv_obj_align(s_btn[b], LV_ALIGN_CENTER, x, y);
        lv_label_set_text(s_btn_lbl[b], it->label);
        paint(s_btn[b], s_btn_lbl[b], it->online, it->on, it->busy);
        lv_obj_remove_flag(s_btn[b], LV_OBJ_FLAG_HIDDEN);
    }

    if (s_light_idx >= 0) {
        const mi_tuya_item_t *it = &s_view.items[s_light_idx];
        lv_label_set_text_fmt(s_light_lbl, "%s - %s", it->label,
                              !it->online ? "sin conexion" : !it->on ? "apagada" : it->sync ? "con la tele" : "color");
        paint(s_light_power, NULL, it->online, it->on, it->busy);
        paint(s_light_sync, NULL, it->online, it->on && it->sync, it->busy);
        if (!lv_obj_has_state(s_light_bright, LV_STATE_PRESSED)) {
            int pct = it->v / 10;
            lv_slider_set_value(s_light_bright, pct < 10 ? 10 : pct > 100 ? 100 : pct, LV_ANIM_OFF);
        }
        /* Siempre toma el toque (si no, el arrastre pasa de página); atenuado con la tele. */
        lv_obj_set_style_opa(s_light_bright, (!it->online || it->sync) ? LV_OPA_50 : LV_OPA_COVER, 0);
        lv_obj_remove_flag(s_light_bright, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_light_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_light_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_light_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_light_row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_light_bright, LV_OBJ_FLAG_HIDDEN);
    }

    if (!CONFIG_MI_HOME_TUYA_URL[0]) {
        lv_label_set_text(s_status, "Falta MI_HOME_TUYA_URL");
    } else if (s_view.loading && !s_view.count) {
        lv_label_set_text(s_status, "Cargando...");
    } else if (s_view.error) {
        lv_label_set_text(s_status, "Sin respuesta de la nube");
    } else {
        int on = 0;
        for (int b = 0; b < sw; b++) on += s_view.items[s_sw_idx[b]].on;
        lv_label_set_text_fmt(s_status, "%d de %d encendidos%s", on, sw, s_view.loading ? " ..." : "");
    }
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    mi_home_tuya_refresh();
}

void mi_plugs_build(lv_obj_t *tile)
{
    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = label(tile, &lv_font_montserrat_20, 0xFFFFFF, "Enchufes");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -182);
    s_status = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "Cargando...");
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, -156);

    for (int b = 0; b < MAX_SWITCHES; b++) {
        s_btn[b] = button(tile, BTN_W, BTN_H, C_OFF);
        s_btn_lbl[b] = label(s_btn[b], &lv_font_montserrat_14, 0xFFFFFF, "");
        lv_obj_center(s_btn_lbl[b]);
        lv_obj_add_event_cb(s_btn[b], switch_cb, LV_EVENT_CLICKED, (void *)(intptr_t)b);
        lv_obj_add_flag(s_btn[b], LV_OBJ_FLAG_HIDDEN);
    }

    s_light_lbl = label(tile, &lv_font_montserrat_14, 0xC8C8D0, "");
    lv_obj_align(s_light_lbl, LV_ALIGN_CENTER, 0, 62);
    lv_obj_add_flag(s_light_lbl, LV_OBJ_FLAG_HIDDEN);

    /* Fila de la barra: encendido, con la tele y tres colores. */
    s_light_row = lv_obj_create(tile);
    lv_obj_remove_style_all(s_light_row);
    lv_obj_set_size(s_light_row, 5 * 52 + 4 * 10, 52);
    lv_obj_align(s_light_row, LV_ALIGN_CENTER, 0, 136);
    lv_obj_remove_flag(s_light_row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_light_row, LV_OBJ_FLAG_HIDDEN);

    s_light_power = button(s_light_row, 52, 52, C_OFF);
    lv_obj_align(s_light_power, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_center(label(s_light_power, &lv_font_montserrat_20, 0xFFFFFF, LV_SYMBOL_POWER));
    lv_obj_add_event_cb(s_light_power, light_power_cb, LV_EVENT_CLICKED, NULL);

    s_light_sync = button(s_light_row, 52, 52, C_OFF);
    lv_obj_align(s_light_sync, LV_ALIGN_LEFT_MID, 62, 0);
    lv_obj_center(label(s_light_sync, &lv_font_montserrat_14, 0xFFFFFF, "TV"));
    lv_obj_add_event_cb(s_light_sync, light_sync_cb, LV_EVENT_CLICKED, NULL);

    for (int i = 0; i < (int)(sizeof(SWATCHES) / sizeof(SWATCHES[0])); i++) {
        lv_obj_t *b = button(s_light_row, 52, 52, SWATCHES[i].bg);
        lv_obj_align(b, LV_ALIGN_LEFT_MID, 124 + 62 * i, 0);
        lv_obj_add_event_cb(b, swatch_cb, LV_EVENT_CLICKED, (void *)&SWATCHES[i]);
    }

    s_light_bright = lv_slider_create(tile);
    lv_obj_set_size(s_light_bright, 220, 14);
    lv_obj_align(s_light_bright, LV_ALIGN_CENTER, 0, 90);
    lv_slider_set_range(s_light_bright, 10, 100);
    lv_obj_set_style_bg_color(s_light_bright, lv_color_hex(0x33333A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_light_bright, lv_color_hex(C_ON), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_light_bright, lv_color_white(), LV_PART_KNOB);
    lv_obj_remove_flag(s_light_bright, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER |
                                       LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_light_bright, light_bright_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_light_bright, LV_OBJ_FLAG_HIDDEN);

    /* Releer: junto al título, para dejarle el fondo al brillo. */
    lv_obj_t *rf = button(tile, 36, 36, 0x202024);
    lv_obj_align(rf, LV_ALIGN_CENTER, 92, -182);
    lv_obj_center(label(rf, &lv_font_montserrat_16, 0xC8C8D0, LV_SYMBOL_REFRESH));
    lv_obj_add_event_cb(rf, refresh_cb, LV_EVENT_CLICKED, NULL);

    mi_home_tuya_start();
    s_sync = lv_timer_create(sync_cb, SYNC_MS, NULL);
    s_poll = lv_timer_create(poll_cb, POLL_MS, NULL);
    lv_timer_pause(s_sync);
    lv_timer_pause(s_poll);
    ESP_LOGI(TAG, "pagina Enchufes lista");
}

void mi_plugs_set_visible(bool visible)
{
    if (!s_sync) return;
    if (visible) {
        mi_home_tuya_refresh();
        s_seen = UINT32_MAX;
        lv_timer_resume(s_sync);
        lv_timer_reset(s_poll);
        lv_timer_resume(s_poll);
    } else {
        lv_timer_pause(s_sync);
        lv_timer_pause(s_poll);
    }
}

#endif
