// mi-gadget: pantalla "Casa", a la derecha de Koko. Para la pantalla redonda:
// una rueda de color en el borde y, al centro, encendido, brillo y atajos
// (blanco cálido, blanco frío, Relax, TV). Todo va directo a los focos WiZ.
// Textos sin acentos: las Montserrat de LVGL solo traen ASCII.

#include "mi_home.h"

#if CONFIG_MI_HOME_ENABLE

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "mi_home_ui";

#define SYNC_MS 150
#define RING_W 40

static lv_obj_t *s_tile, *s_ring, *s_knob, *s_status, *s_power, *s_power_lbl, *s_bright, *s_bright_lbl;
static lv_timer_t *s_sync;
static uint16_t *s_ring_buf;
static int s_w, s_cx, s_cy, s_r_out, s_r_in;
static uint32_t s_seen = UINT32_MAX;
static bool s_dragging;
static bool s_on;
static int s_count;

/* ---- color ------------------------------------------------------------- */

static void hsv_rgb(float h, uint8_t *r, uint8_t *g, uint8_t *b)
{
    h = fmodf(h, 360.0f);
    if (h < 0) h += 360.0f;
    float x = 1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f);
    float rf = 0, gf = 0, bf = 0;
    switch ((int)(h / 60.0f)) {
    case 0: rf = 1; gf = x; break;
    case 1: rf = x; gf = 1; break;
    case 2: gf = 1; bf = x; break;
    case 3: gf = x; bf = 1; break;
    case 4: rf = x; bf = 1; break;
    default: rf = 1; bf = x; break;
    }
    *r = (uint8_t)(rf * 255);
    *g = (uint8_t)(gf * 255);
    *b = (uint8_t)(bf * 255);
}

static float rgb_hue(uint8_t r, uint8_t g, uint8_t b)
{
    float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
    float mx = fmaxf(rf, fmaxf(gf, bf)), mn = fminf(rf, fminf(gf, bf)), d = mx - mn;
    if (d <= 0) return 0;
    float h = mx == rf ? fmodf((gf - bf) / d, 6.0f) : mx == gf ? (bf - rf) / d + 2 : (rf - gf) / d + 4;
    h *= 60.0f;
    return h < 0 ? h + 360.0f : h;
}

/* Ángulo de pantalla (0 arriba, horario) <-> tono. */
static float point_hue(int dx, int dy)
{
    float a = atan2f((float)dx, (float)-dy) * 180.0f / (float)M_PI;
    return a < 0 ? a + 360.0f : a;
}

/* ---- rueda ------------------------------------------------------------- */

static void draw_ring(void)
{
    for (int y = 0; y < s_w; y++) {
        for (int x = 0; x < s_w; x++) {
            float dx = x + 0.5f - s_cx, dy = y + 0.5f - s_cy;
            float d = sqrtf(dx * dx + dy * dy);
            uint16_t px = 0;
            if (d > s_r_in - 1 && d < s_r_out + 1) {
                uint8_t r, g, b;
                hsv_rgb(point_hue((int)dx, (int)dy), &r, &g, &b);
                /* Bordes suaves: un pixel de fundido a negro. */
                float k = fminf(fminf(d - (s_r_in - 1), (s_r_out + 1) - d), 1.0f);
                px = lv_color_to_u16(lv_color_make((uint8_t)(r * k), (uint8_t)(g * k), (uint8_t)(b * k)));
            }
            s_ring_buf[y * s_w + x] = px;
        }
    }
}

static void place_knob(float hue)
{
    float a = hue * (float)M_PI / 180.0f;
    float rm = (s_r_in + s_r_out) / 2.0f;
    int x = (int)(s_cx + rm * sinf(a)), y = (int)(s_cy - rm * cosf(a));
    lv_obj_set_pos(s_knob, x - lv_obj_get_width(s_knob) / 2, y - lv_obj_get_height(s_knob) / 2);
}

static void ring_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_dragging = false;
        return;
    }
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING) return;
    lv_point_t p;
    lv_area_t a;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(s_ring, &a);
    int dx = p.x - a.x1 - s_cx, dy = p.y - a.y1 - s_cy;
    int d = (int)sqrtf((float)(dx * dx + dy * dy));
    if (code == LV_EVENT_PRESSED) {
        /* En el anillo, el arrastre elige color; fuera, pasa de página. */
        s_dragging = d >= s_r_in - 18 && d <= s_r_out + 12;
        if (s_dragging) {
            lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        } else {
            lv_obj_add_flag(s_ring, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        }
    }
    if (!s_dragging || d < 30) return;
    float hue = point_hue(dx, dy);
    mi_wiz_pilot_t pl = { .fields = MI_WIZ_STATE | MI_WIZ_RGB, .on = true };
    hsv_rgb(hue, &pl.r, &pl.g, &pl.b);
    place_knob(hue);
    lv_obj_remove_flag(s_knob, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(s_knob, lv_color_make(pl.r, pl.g, pl.b), 0);
    mi_home_wiz_set(&pl);
}

/* ---- controles --------------------------------------------------------- */

static void power_cb(lv_event_t *e)
{
    (void)e;
    if (!s_count) {
        mi_home_wiz_refresh();
        return;
    }
    mi_wiz_pilot_t p = { .fields = MI_WIZ_STATE, .on = !s_on };
    mi_home_wiz_set(&p);
}

static void bright_cb(lv_event_t *e)
{
    /* Solo estos dos: con LV_EVENT_ALL también llegan los de dibujo, y cambiar
     * el texto mientras LVGL pinta aborta (lv_inv_area durante el render). */
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) return;
    int v = lv_slider_get_value(s_bright);
    lv_label_set_text_fmt(s_bright_lbl, "Brillo %d%%", v);
    {
        mi_wiz_pilot_t p = { .fields = MI_WIZ_DIMMING, .dimming = v };
        mi_home_wiz_set(&p);
    }
}

typedef struct {
    const char *text;
    uint32_t bg;
    uint32_t fg;
    uint32_t fields;
    int temp;
    int scene;
} chip_t;

static const chip_t CHIPS[] = {
    { "Calida", 0xFFB45A, 0x1A1205, MI_WIZ_TEMP, 2700, 0 },
    { "Fria", 0xDCE6FF, 0x101420, MI_WIZ_TEMP, 6500, 0 },
    { "Relax", 0x4A2E6E, 0xFFFFFF, MI_WIZ_SCENE, 0, 16 },
    { "TV", 0x23406E, 0xFFFFFF, MI_WIZ_SCENE, 0, 18 },
};

static void chip_cb(lv_event_t *e)
{
    const chip_t *c = lv_event_get_user_data(e);
    mi_wiz_pilot_t p = { .fields = MI_WIZ_STATE | c->fields, .on = true, .temp = c->temp, .scene = c->scene };
    mi_home_wiz_set(&p);
    lv_obj_add_flag(s_knob, LV_OBJ_FLAG_HIDDEN);
}

static void refresh_cb(lv_event_t *e)
{
    (void)e;
    mi_home_wiz_refresh();
}

static lv_obj_t *round_button(lv_obj_t *parent, int size, uint32_t bg, int x, int y)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_align(b, LV_ALIGN_CENTER, x, y);
    return b;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text, int x, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_CENTER, x, y);
    return l;
}

/* ---- estado ------------------------------------------------------------ */

static void sync_cb(lv_timer_t *t)
{
    (void)t;
    mi_wiz_view_t v;
    uint32_t ver = mi_home_wiz_view(&v);
    if (ver == s_seen) return;
    s_seen = ver;
    s_on = v.on;
    s_count = v.count;
    if (v.searching) {
        lv_label_set_text(s_status, "Buscando focos...");
    } else if (!v.count) {
        lv_label_set_text(s_status, "Sin focos en la red");
    } else {
        lv_label_set_text_fmt(s_status, "%d foco%s - %s", v.count, v.count == 1 ? "" : "s",
                              v.on ? "encendidos" : "apagados");
    }
    lv_color_t c = lv_color_make(v.r, v.g, v.b);
    lv_obj_set_style_bg_color(s_power, v.on ? c : lv_color_hex(0x2A2A30), 0);
    lv_obj_set_style_text_color(s_power_lbl, v.on ? lv_color_hex(0x101010) : lv_color_hex(0xFFFFFF), 0);
    if (!lv_obj_has_state(s_bright, LV_STATE_PRESSED) && v.count) {
        int d = v.dimming < 10 ? 10 : v.dimming;
        lv_slider_set_value(s_bright, d, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_bright_lbl, "Brillo %d%%", d);
    }
    if (!s_dragging) {
        if (v.count && !v.white && !v.scene) {
            place_knob(rgb_hue(v.r, v.g, v.b));
            lv_obj_set_style_bg_color(s_knob, c, 0);
            lv_obj_remove_flag(s_knob, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_knob, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void mi_home_build(lv_obj_t *tile)
{
    s_tile = tile;
    lv_display_t *disp = lv_display_get_default();
    int w = lv_display_get_horizontal_resolution(disp), h = lv_display_get_vertical_resolution(disp);
    s_w = w < h ? w : h;
    s_cx = s_cy = s_w / 2;
    s_r_out = s_w / 2 - 8;
    s_r_in = s_r_out - RING_W;

    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);

    s_ring_buf = heap_caps_malloc((size_t)s_w * s_w * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_ring_buf) {
        ESP_LOGE(TAG, "sin memoria para la rueda");
        label(tile, &lv_font_montserrat_20, 0xFFFFFF, "Sin memoria", 0, 0);
        return;
    }
    draw_ring();
    s_ring = lv_canvas_create(tile);
    lv_canvas_set_buffer(s_ring, s_ring_buf, s_w, s_w, LV_COLOR_FORMAT_RGB565);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(s_ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_ring, ring_cb, LV_EVENT_ALL, NULL);

    s_knob = lv_obj_create(s_ring);
    lv_obj_set_size(s_knob, 30, 30);
    lv_obj_set_style_radius(s_knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(s_knob, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_knob, 4, 0);
    lv_obj_set_style_shadow_width(s_knob, 0, 0);
    lv_obj_remove_flag(s_knob, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_knob, LV_OBJ_FLAG_HIDDEN);

    label(tile, &lv_font_montserrat_20, 0xFFFFFF, "Focos", 0, -150);
    s_status = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "Buscando focos...", 0, -124);

    s_power = round_button(tile, 104, 0x2A2A30, 0, -50);
    s_power_lbl = label(s_power, &lv_font_montserrat_28, 0xFFFFFF, LV_SYMBOL_POWER, 0, 0);
    lv_obj_add_event_cb(s_power, power_cb, LV_EVENT_CLICKED, NULL);

    s_bright_lbl = label(tile, &lv_font_montserrat_14, 0xC8C8D0, "Brillo 100%", 0, 22);
    s_bright = lv_slider_create(tile);
    lv_obj_set_size(s_bright, 220, 14);
    lv_obj_align(s_bright, LV_ALIGN_CENTER, 0, 46);
    lv_slider_set_range(s_bright, 10, 100);
    lv_slider_set_value(s_bright, 100, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_bright, lv_color_hex(0x33333A), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bright, lv_color_hex(0xFFD27A), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bright, lv_color_white(), LV_PART_KNOB);
    lv_obj_remove_flag(s_bright, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER |
                                 LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_bright, bright_cb, LV_EVENT_ALL, NULL);

    for (int i = 0; i < (int)(sizeof(CHIPS) / sizeof(CHIPS[0])); i++) {
        lv_obj_t *b = round_button(tile, 56, CHIPS[i].bg, -99 + 66 * i, 102);
        label(b, &lv_font_montserrat_14, CHIPS[i].fg, CHIPS[i].text, 0, 0);
        lv_obj_add_event_cb(b, chip_cb, LV_EVENT_CLICKED, (void *)&CHIPS[i]);
    }

    lv_obj_t *rf = round_button(tile, 40, 0x202024, 0, 160);
    label(rf, &lv_font_montserrat_16, 0xC8C8D0, LV_SYMBOL_REFRESH, 0, 0);
    lv_obj_add_event_cb(rf, refresh_cb, LV_EVENT_CLICKED, NULL);

    mi_home_wiz_start();
    s_sync = lv_timer_create(sync_cb, SYNC_MS, NULL);
    lv_timer_pause(s_sync);
    ESP_LOGI(TAG, "pantalla Casa lista (%dx%d, rueda %d-%d)", s_w, s_w, s_r_in, s_r_out);
}

/* Definido en private/mi_logo.c, que no se versiona: sin él, no hay logo. */
#if MI_HOME_HAS_LOGO
extern const lv_image_dsc_t mi_logo;
#endif

lv_obj_t *mi_home_add_logo(lv_obj_t *face, int top_y)
{
#if !MI_HOME_HAS_LOGO
    (void)face;
    (void)top_y;
    return NULL;
#else
    lv_obj_t *img = lv_image_create(face);
    lv_image_set_src(img, &mi_logo);
    /* A8: se pinta con el color de recolor; el gris claro de los tatuajes de Koko. */
    lv_obj_set_style_image_recolor(img, lv_color_hex(0xCFC6B8), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_style_image_opa(img, LV_OPA_80, 0);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(img, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_align(img, LV_ALIGN_TOP_MID, 0, top_y);
    return img;
#endif
}

void mi_home_set_visible(bool visible)
{
    if (!s_sync) return;
    if (visible) {
        mi_home_wiz_refresh();
        s_seen = UINT32_MAX;
        lv_timer_resume(s_sync);
    } else {
        lv_timer_pause(s_sync);
    }
}

#endif
