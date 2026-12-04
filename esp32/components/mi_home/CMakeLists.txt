# mi-gadget: pantalla "Casa" (focos WiZ directo desde la placa). Vacía sin CONFIG_MI_HOME_ENABLE.
# private/mi_logo.c (gitignored) trae el logo personal de la cara; sin él no hay logo.
set(srcs "mi_home_wiz.c" "mi_home_ui.c" "mi_home_tuya.c" "mi_plugs_ui.c")
set(has_logo OFF)
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/private/mi_logo.c")
    list(APPEND srcs "private/mi_logo.c")
    set(has_logo ON)
endif()
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       REQUIRES lvgl
                       PRIV_REQUIRES mi_lan cjson esp_netif esp_http_client mbedtls esp_hw_support log freertos)
if(has_logo)
    set_source_files_properties("mi_home_ui.c" PROPERTIES COMPILE_DEFINITIONS "MI_HOME_HAS_LOGO=1")
endif()
