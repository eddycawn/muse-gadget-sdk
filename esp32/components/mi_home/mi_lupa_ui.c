// mi-gadget: página "Lupa", a la derecha de TV. La lámpara se controla por
// infrarrojo (emisor de Smart Life) a través del Worker, con los botones que
// aprendiste en la app: encendido, apagado, rojo, magenta, base y "Base lupa".
// Infrarrojo no reporta estado: los botones solo mandan, no muestran si está prendida.
// Textos sin acentos: las Montserrat de LVGL solo traen ASCII.

#include "mi_home.h"

#if CONFIG_MI_HOME_ENABLE

#include "esp_log.h"

static const char *TAG = "mi_lupa_ui";

static lv_obj_t *s_status;

typedef struct {
    const char *text;
    uint32_t bg, fg;
    int size, x, y;
    const char *k;     /* clave en TUYA_IR del Worker */
} ir_btn_t;

static const ir_btn_t BTNS[] = {
    { LV_SYMBOL_POWER, 0xFFD27A, 0x1A1205, 92, -58, -58, "lupa_on" },
    { LV_SYMBOL_POWER, 0x2A2A30, 0x8A8A94, 92, 58, -58, "lupa_off" },
    { "", 0xFF2A2A, 0, 58, -99, 62, "lupa_red" },
    { "", 0xE01EC8, 0, 58, -33, 62, "lupa_magenta" },
    { "Base", 0x3A3A44, 0xFFFFFF, 58, 33, 62, "lupa_base" },
    { LV_SYMBOL_OK, 0xFFB45A, 0x1A1205, 58, 99, 62, "lupa_fav" },
};

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static void press_cb(lv_event_t *e)
{
    const ir_btn_t *b = lv_event_get_user_data(e);
    mi_home_tuya_press(b->k);
    lv_label_set_text(s_status, "Enviado");
}

void mi_lupa_build(lv_obj_t *tile)
{
    lv_obj_set_style_bg_color(tile, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(tile, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *title = label(tile, &lv_font_montserrat_20, 0xFFFFFF, "Lupa");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -170);
    s_status = label(tile, &lv_font_montserrat_14, 0x9A9AA6, "Infrarrojo");
    lv_obj_align(s_status, LV_ALIGN_CENTER, 0, -144);

    for (int i = 0; i < (int)(sizeof(BTNS) / sizeof(BTNS[0])); i++) {
        const ir_btn_t *d = &BTNS[i];
        lv_obj_t *b = lv_button_create(tile);
        lv_obj_set_size(b, d->size, d->size);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(d->bg), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_align(b, LV_ALIGN_CENTER, d->x, d->y);
        if (d->text[0]) {
            lv_obj_center(label(b, d->size > 80 ? &lv_font_montserrat_28 : &lv_font_montserrat_14, d->fg, d->text));
        }
        lv_obj_add_event_cb(b, press_cb, LV_EVENT_CLICKED, (void *)d);
    }

    /* Leyendas bajo los botones grandes y el favorito. */
    lv_obj_t *on = label(tile, &lv_font_montserrat_14, 0xC8C8D0, "Prender");
    lv_obj_align(on, LV_ALIGN_CENTER, -58, 0);
    lv_obj_t *off = label(tile, &lv_font_montserrat_14, 0xC8C8D0, "Apagar");
    lv_obj_align(off, LV_ALIGN_CENTER, 58, 0);
    lv_obj_t *fav = label(tile, &lv_font_montserrat_14, 0xC8C8D0, "Base lupa: tu color");
    lv_obj_align(fav, LV_ALIGN_CENTER, 0, 112);

    mi_home_tuya_start();
    ESP_LOGI(TAG, "pagina Lupa lista");
}

#endif
