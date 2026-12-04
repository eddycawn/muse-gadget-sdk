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

#ifdef __cplusplus
}
#endif
