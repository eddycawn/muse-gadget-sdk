# mi-tts: voz de las respuestas desde cualquier red

Cloudflare Worker (plan gratis) que hace lo mismo que `../tts_server.py`, pero en la nube:
la placa le manda el texto de cada respuesta y recibe MP3 (Edge TTS, voz `es-MX-DaliaNeural`).
Así la voz funciona en casa, con el hotspot del celular o en cualquier Wi-Fi, sin la Mac.

Edge TTS **no es una API oficial** de Microsoft. Si deja de funcionar, la placa vuelve a mostrar
las respuestas en texto.

## Contrato

- `POST /tts?voice=es-MX-DaliaNeural`, con el texto UTF-8 en el cuerpo y la cabecera
  `X-TTS-Token`. Responde `200 audio/mpeg` en streaming, `401` si el token no cuadra, `204` si
  no queda nada que leer y `502` si Microsoft falla.
- `GET /health` → `ok`.
- Sin el secreto `MI_TTS_TOKEN` responde `500` a todo `/tts`: nunca queda abierto al público.
- No registra el texto.

## Archivos

- `src/drm.js`: token `Sec-MS-GEC` v2, port de `edge_tts/drm.py` (edge-tts 7.4.2). Se comprueba
  contra Python con `test/drm_check.sh`.
- `src/index.js`: limpieza de markdown/emojis, WebSocket a Microsoft y streaming del MP3.

## Desplegar (una vez)

```bash
cd tools/mi-gadget/tts-worker
npm install
npx wrangler login                 # abre el navegador: tu cuenta de Cloudflare
npx wrangler deploy                # imprime https://mi-tts.<subdominio>.workers.dev
# mismo token que CONFIG_MI_TTS_TOKEN de esp32/sdkconfig.secrets, sin mostrarlo:
sed -n 's/^CONFIG_MI_TTS_TOKEN="\(.*\)"$/\1/p' ../../../esp32/sdkconfig.secrets | npx wrangler secret put MI_TTS_TOKEN
```

Después, en `esp32/sdkconfig.secrets`, pon `CONFIG_MI_TTS_URL="https://mi-tts.<subdominio>.workers.dev/tts"`,
aplica el overlay de secretos, compila y flashea. La placa valida el certificado con el paquete
de CAs de ESP-IDF.

## Probar en local

```bash
umask 077; sed -n 's/^CONFIG_MI_TTS_TOKEN="\(.*\)"$/MI_TTS_TOKEN=\1/p' ../../../esp32/sdkconfig.secrets > .dev.vars
npx wrangler dev --port 8787
```

`.dev.vars`, `node_modules/` y `.wrangler/` están en `.gitignore`.

## Límites

- Plan gratis de Workers: 100 000 peticiones al día, de sobra para esto.
- Respuestas de hasta 4000 caracteres. La placa guarda hasta 512 KB de MP3 por respuesta
  (~85 s de audio).
