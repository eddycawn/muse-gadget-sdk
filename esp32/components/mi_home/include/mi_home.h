// mi-gadget: pantalla "Casa" (a la derecha de Koko, antes de Ajustes) para
// controlar los focos WiZ directo desde la placa, sin pasar por Muse.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_MI_HOME_ENABLE
#include "lvgl.h"

// Hilo de LVGL: llena la página del tileview.
void mi_home_build(lv_obj_t *tile);

// Hilo de LVGL: la página se ve o se dejó de ver (busca los focos al entrar).
void mi_home_set_visible(bool visible);

// Hilo de LVGL: página "Enchufes" (Tuya por el Worker), a la derecha de Casa.
void mi_plugs_build(lv_obj_t *tile);
void mi_plugs_set_visible(bool visible);

// Hilo de LVGL: pone el logo personal chico arriba de la cara (si private/mi_logo.c existe).
void mi_home_add_logo(lv_obj_t *face);
#endif

// ---- WiZ (cualquier hilo) ---------------------------------------------------

#define MI_WIZ_MAX 8

enum {
    MI_WIZ_STATE = 1 << 0,
    MI_WIZ_DIMMING = 1 << 1,
    MI_WIZ_RGB = 1 << 2,
    MI_WIZ_TEMP = 1 << 3,
    MI_WIZ_SCENE = 1 << 4,
};

typedef struct {
    uint32_t fields;      // MI_WIZ_*
    bool on;
    int dimming;          // 10..100
    uint8_t r, g, b;
    int temp;             // kelvin
    int scene;
} mi_wiz_pilot_t;

typedef struct {
    int count;            // focos encontrados
    bool searching;
    bool on;              // alguno prendido
    int dimming;
    uint8_t r, g, b;      // color mostrado (aprox. para blanco/escena)
    bool white;
    int scene;
} mi_wiz_view_t;

void mi_home_wiz_start(void);
void mi_home_wiz_refresh(void);
void mi_home_wiz_set(const mi_wiz_pilot_t *p);       // al último gana; se manda a todos
uint32_t mi_home_wiz_view(mi_wiz_view_t *out);       // devuelve una versión que cambia con el estado

// ---- Tuya por el Worker (cualquier hilo) ---------------------------------------

#define MI_TUYA_MAX 12

typedef struct {
    char k[16];
    char label[20];
    bool light;           // barra: encendido, sync con la tele y color
    bool online;
    bool on;
    bool sync;
    int h, s, v;          // color de la barra (h 0-360, s/v 0-1000)
    bool busy;            // hay un cambio en camino
} mi_tuya_item_t;

typedef struct {
    int count;
    bool loading;
    bool error;           // la última lectura falló
    mi_tuya_item_t items[MI_TUYA_MAX];
} mi_tuya_view_t;

void mi_home_tuya_start(void);
void mi_home_tuya_refresh(void);
void mi_home_tuya_set_on(const char *k, bool on);
void mi_home_tuya_set_sync(const char *k, bool sync);
void mi_home_tuya_set_colour(const char *k, int h, int s, int v);
uint32_t mi_home_tuya_view(mi_tuya_view_t *out);

#ifdef __cplusplus
}
#endif
