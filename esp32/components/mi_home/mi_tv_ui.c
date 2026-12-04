// mi-gadget: página "TV", a la derecha de Enchufes. Atajos a las apps del Fire
// TV, flechas y OK, atrás/inicio, volumen, pausa, despertar y "Cine" (despierta
// la tele, pone la barra con la tele y los focos WiZ en la escena TV).
// Textos sin acentos: las Montserrat de LVGL solo traen ASCII.

#include "mi_home.h"

#if CONFIG_MI_HOME_ENABLE

#include <string.h>

#include "esp_log.h"

static const char *TAG = "mi_tv_ui";

#define SYNC_MS 200
#define WIZ_SCENE_TV 18

static lv_obj_t *s_status;
static lv_timer_t *s_sync;
static mi_firetv_state_t s_seen = (mi_firetv_state_t)-1;

typedef struct {
    const char *text;
    uint32_t bg, fg;
    const char *app;
} app_t;

/* appId de /v1/FireTV/appsV2 en tu Fire TV; Prime viene integrado (com.amazon.firebat; com.amazon.avod dice que no está). */
static const app_t APPS[] = {
    { "N", 0xE50914, 0xFFFFFF, "com.netflix.ninja" },
    { "prime", 0x00A8E1, 0xFFFFFF, "com.amazon.firebat" },
    { "D+", 0x113CCF, 0xFFFFFF, "com.disney.disneyplus" },
    { "max", 0x5822B4, 0xFFFFFF, "com.hbo.hbonow" },
    { LV_SYMBOL_PLAY, 0xFF0000, 0xFFFFFF, "com.amazon.firetv.youtube" },
};

typedef struct {
    const char *text;
    int x, y, size;
    const char *key;     /* /v1/FireTV?action= */
    const char *media;   /* /v1/media?action= */
    const char *ir;      /* botón infrarrojo de la tele (Worker /tuya/set press) */
} tvkey_t;

static const tvkey_t KEYS[] = {
    { LV_SYMBOL_UP, 0, -52, 48, "dpad_up", NULL, NULL },
    { LV_SYMBOL_DOWN, 0, 52, 48, "dpad_down", NULL, NULL },
    { LV_SYMBOL_LEFT, -56, 0, 48, "dpad_left", NULL, NULL },
    { LV_SYMBOL_RIGHT, 56, 0, 48, "dpad_right", NULL, NULL },
    { "OK", 0, 0, 52, "select", NULL, NULL },
    { LV_SYMBOL_LEFT LV_SYMBOL_LEFT, -150, -30, 48, "back", NULL, NULL },
    { LV_SYMBOL_HOME, -150, 30, 48, "home", NULL, NULL },
    /* Volumen de la tele por infrarrojo (el del Fire TV no siempre le llega). */
    { LV_SYMBOL_VOLUME_MAX, 150, -30, 48, NULL, NULL, "tv_volup" },
    { LV_SYMBOL_MINUS, 150, 30, 48, NULL, NULL, "tv_voldn" },
    { LV_SYMBOL_MUTE, -96, 112, 50, "mute", NULL, NULL },
    { LV_SYMBOL_PLAY LV_SYMBOL_PAUSE, -32, 112, 50, NULL, "play", NULL },
};

static lv_obj_t *button(lv_obj_t *parent, int size, uint32_t bg, int x, int y)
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

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static void app_cb(lv_event_t *e)
{
    const app_t *a = lv_event_get_user_data(e);
    mi_firetv_app(a->app);
}

static void key_cb(lv_event_t *e)
{
    const tvkey_t *k = lv_event_get_user_data(e);
    if (k->ir) {
        mi_home_tuya_press(k->ir);
    } else if (k->key) {
        mi_firetv_key(k->key);
    } else {
        mi_firetv_media(k->media);
    }
}

/* Infrarrojo a la tele (Polaroid) por el emisor de Smart Life y el Worker. */
typedef struct {
    const char *text;
    const char *k;
} ir_t;

static const ir_t TV_IR[] = {
    { LV_SYMBOL_POWER, "tv_power" },
    { "HDMI", "tv_hdmi" },   /* el botón HDMI aprendido en Smart Life */
    { "Entr", "tv_input" },
};

static void ir_cb(lv_event_t *e)
{
    const ir_t *ir = lv_event_get_user_data(e);
    mi_home_tuya_press(ir->k);
    lv_label_set_text(s_status, "Infrarrojo enviado");
    s_seen = (mi_firetv_state_t)-1;
}

static void wake_cb(lv_event_t *e)
{
    (void)e;
    mi_firetv_wake();
}

/* Cine: tele despierta, barra siguiendo la tele y focos en la escena TV. */
static void cine_cb(lv_event_t *e)
{
    (void)e;
    mi_firetv_wake();
    mi_wiz_pilot_t p = { .fields = MI_WIZ_STATE | MI_WIZ_SCENE | MI_WIZ_DIMMING, .on = true,
                         .scene = WIZ_SCENE_TV, .dimming = 30 };
    mi_home_wiz_refresh();   /* por si no se ha abierto Focos: primero los busca */
    mi_home_wiz_set(&p);
    static mi_tuya_view_t v;   /* grande para la pila de LVGL */
    mi_home_tuya_view(&v);
    const char *light = "barra";   /* la clave del Worker si Enchufes aún no cargó */
    for (int i = 0; i < v.count; i++) {
        if (v.items[i].light) {
            light = v.items[i].k;
            break;
        }
    }
    mi_home_tuya_set_sync(light, true);
    lv_label_set_text(s_status, "Modo cine");
    s_seen = MI_FIRETV_BUSY;
}

static void sync_cb(lv_timer_t *t)
{
    (void)t;
    mi_firetv_state_t st = mi_firetv_state();
    if (st == s_seen) return;
    s_seen = st;
    if (!mi_firetv_configured()) {
        lv_label_set_text(s_status, "Fire TV sin emparejar");
    } else if (st == MI_FIRETV_BUSY) {
        lv_label_set_text(s_status, "Enviando...");
    } else if (st == MI_FIRETV_FAILED) {
        lv_label_set_text(s_status, "El Fire TV no contesta");
    } else {
        lv_label_set_text(s_status, "Fire TV");
    }
}

void mi_tv_build(lv_obj_t *tile)
{
    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = label(tile, &lv_font_montserrat_20, 0xFFFFFF, "TV");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -186);
    s_status = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "Fire TV");
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, -162);

    for (int i = 0; i < (int)(sizeof(APPS) / sizeof(APPS[0])); i++) {
        lv_obj_t *b = button(tile, 54, APPS[i].bg, -128 + 64 * i, -116);
        lv_obj_center(label(b, &lv_font_montserrat_14, APPS[i].fg, APPS[i].text));
        lv_obj_add_event_cb(b, app_cb, LV_EVENT_CLICKED, (void *)&APPS[i]);
    }

    for (int i = 0; i < (int)(sizeof(KEYS) / sizeof(KEYS[0])); i++) {
        const tvkey_t *k = &KEYS[i];
        bool ok = k->key && strcmp(k->key, "select") == 0;
        lv_obj_t *b = button(tile, k->size, ok ? 0x3A3A44 : 0x24242A, k->x, k->y);
        lv_obj_center(label(b, ok ? &lv_font_montserrat_16 : &lv_font_montserrat_14, 0xFFFFFF, k->text));
        lv_obj_add_event_cb(b, key_cb, LV_EVENT_CLICKED, (void *)k);
    }

    lv_obj_t *w = button(tile, 50, 0x24242A, 32, 112);
    lv_obj_center(label(w, &lv_font_montserrat_16, 0xFFFFFF, LV_SYMBOL_POWER));
    lv_obj_add_event_cb(w, wake_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *c = button(tile, 50, 0xFFD27A, 96, 112);
    lv_obj_center(label(c, &lv_font_montserrat_14, 0x1A1205, "Cine"));
    lv_obj_add_event_cb(c, cine_cb, LV_EVENT_CLICKED, NULL);

    /* Fila infrarroja de la tele: encendido, HDMI y entrada. */
    for (int i = 0; i < (int)(sizeof(TV_IR) / sizeof(TV_IR[0])); i++) {
        lv_obj_t *b = button(tile, 46, 0x3A1E24, -56 + 56 * i, 164);
        lv_obj_center(label(b, &lv_font_montserrat_14, 0xFFFFFF, TV_IR[i].text));
        lv_obj_add_event_cb(b, ir_cb, LV_EVENT_CLICKED, (void *)&TV_IR[i]);
    }

    mi_firetv_start();
    mi_home_tuya_start();   /* el infrarrojo va por la misma cola que Enchufes */
    s_sync = lv_timer_create(sync_cb, SYNC_MS, NULL);
    lv_timer_pause(s_sync);
    ESP_LOGI(TAG, "pagina TV lista");
}

void mi_tv_set_visible(bool visible)
{
    if (!s_sync) return;
    if (visible) {
        s_seen = (mi_firetv_state_t)-1;
        lv_timer_resume(s_sync);
    } else {
        lv_timer_pause(s_sync);
    }
}

#endif
