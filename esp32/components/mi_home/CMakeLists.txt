# mi-gadget: pantalla "Casa" (focos WiZ directo desde la placa). Vacía sin CONFIG_MI_HOME_ENABLE.
idf_component_register(SRCS "mi_home_wiz.c" "mi_home_ui.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lvgl
                       PRIV_REQUIRES mi_lan cjson esp_netif esp_hw_support log freertos)
