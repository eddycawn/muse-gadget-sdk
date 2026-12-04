# mi-gadget: comando lan.udp (UDP a la LAN de parte de Muse, para focos WiZ).
idf_component_register(SRCS "mi_lan.c" "mi_lan_cmd.c"
                       INCLUDE_DIRS "include"
                       REQUIRES cjson
                       PRIV_REQUIRES esp_netif esp_hw_support log freertos)
