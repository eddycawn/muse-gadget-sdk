# mi-gadget: voz de las respuestas con un servidor TTS local.
# Siempre se registra (muse lo lista en sus PRIV_REQUIRES); sin
# CONFIG_MI_TTS_ENABLE, mi_tts_start() devuelve NULL y no se compila nada más.
idf_component_register(SRCS "mi_tts.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_http_client esp_timer mbedtls)
