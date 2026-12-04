# NOTAS — mi-gadget

Bitácora de lo aprendido. Nada de tokens, contraseñas ni SSIDs aquí: el fork es público.

## Entorno (2026-12-03)

- macOS 26.5.2, Apple Silicon (arm64).
- Homebrew 7.0.19; `gh` 2.106.0, cmake 4.5.1, ninja 1.13.2, dfu-util 0.11, ccache 4.14.4, python 3.12.16.
- **ESP-IDF v6.0.3** en `~/esp/esp-idf-v6.0.3`, toolchain solo `esp32s3`.
  - El SDK exige exactamente esa versión (`esp32/AGENTS.md:32`); Waveshare dice ≥ 5.5, pero gana el SDK.
  - `tools/board.sh` y `tools/muse/board.sh` encuentran esa ruta solos (`esp32/AGENTS.md:170`).
  - `install.sh` de v6.0.3 NO trae cmake propio: el build usa el cmake 4.5.1 de Homebrew. Vigilar
    errores de `cmake_minimum_required` en componentes viejos del primer build.
  - Toolchain: `xtensa-esp32s3-elf-gcc` esp-15.2.0_20251204; esptool 5.7.0 (dentro del venv de IDF).
  - Ocupa: `~/esp` 678 MB, `~/.espressif` 4.7 GB.
  - Activar en cada terminal: `. ~/esp/esp-idf-v6.0.3/export.sh` (con python@3.12 de Homebrew primero en PATH).
- Git: identidad local del repo con el correo noreply de GitHub.

## Placa

- **Confirmada (2026-12-03): Waveshare ESP32-S3-Touch-AMOLED-1.75C.**
  - USB nativo Espressif `303a:1001` "USB JTAG/serial debug unit" → `/dev/cu.usbmodem1101`.
  - `esptool flash-id`: ESP32-S3 (QFN56) rev v0.2, PSRAM embebida 8 MB (AP_3v3), cristal 40 MHz,
    flash GigaDevice (`c8`/`4019`) **32 MB**, quad, 3.3 V.
  - 32 MB la distingue sin ambigüedad: 1.75 = 16 MB, 1.43 = 16 MB, 1.43C = 8 MB (`esp32/devices/README.md:51-57`).
- Según el overlay `esp32/devices/sdkconfig.muse-waveshare-s3-175c`: **32 MB de flash**, PSRAM octal 8 MB a 80 MHz.
- Perfil de build: `tools/muse/board.sh build s3` → `esp32/build-muse-waveshare-s3-175c/`.
- Alternativa: `s3-gadget` (añade audio BLE musegadgets, se anuncia `MuseGadget-W175-XXXXXX`).

## Respaldo de fábrica (obligatorio antes de flashear)

- `backups/factory-1.75C-7c0c5f4812d4-20261203-1829.bin` (ignorado por git, solo lectura): 33 554 432 bytes,
  SHA-256 `29c0f8fb…de72e562` (completo en el `.sha256` al lado). Leído a 921600 en 142 s.
- Tabla de particiones de fábrica en `0x8000` (la de Muse va en `0x10000`):
  `nvsfactory` 0x9000 (200 KB) · `nvs` 0x3b000 · `otadata` 0x10d000 · `phy_init` 0x10f000 ·
  `model` 0x110000 (960 KB) · `factory` app 0x200000 (8 MB) · `storage` 0xa00000 (6 MB). 0x1000000–fin en blanco.
- `verify-flash` completo dio *digest mismatch*; por región, todo coincide salvo `nvs`: el firmware de fábrica
  arrancó tras la lectura y reescribió su NVS. El respaldo es una foto coherente; no es error de lectura.
- `nvsfactory` y `model` (datos de fábrica de Waveshare) quedan sobrescritos por el layout de Muse: el respaldo es
  la única copia. Guardar una copia fuera de la Mac.
- Restaurar: `esptool -p PORT -b 921600 write-flash 0 backups/factory-…bin` (pedir OK antes).

## Secretos

- SDK token: `CONFIG_GADGET_SDK_TOKEN` en `esp32/build-muse-*/sdkconfig` (ignorado por `esp32/.gitignore`),
  o por serial `>sdk_token=mgst_…` (queda en NVS). `esp32/AGENTS.md:129`, `esp32/README.md:121`.
- Wi-Fi: lo entrega la app de Muse por BLE al emparejar. `CONFIG_HOMEHUB_WIFI_*` solo para iterar.

## Primer build (2026-12-03)

- `tools/muse/board.sh build s3` OK en 2 min 54 s, 0 warnings de compilación; firmware 1.0.0.
- `muse-gadget.bin` 0x241000 (2.3 MB) en `ota_0` de 4 MB: 44 % libre. Firmada con `dev_signing_key.pem`.
- Confirmado en `sdkconfig`: flash 32MB, PSRAM octal, `partitions_muse.csv`, model id
  `muse-gadget-waveshare-s3-175c`; sin Secure Boot, flash encryption ni eFuse auth (no quema eFuses).
- Token: sembrado en `build-muse-waveshare-s3-175c/sdkconfig` antes del primer configure
  (copiando `esp32/sdkconfig.secrets`); el valor existente gana a los defaults. 0 apariciones en el log.
- cmake 4.5.1 de Homebrew no dio problemas.

## Primer flasheo: hay que borrar la flash

- Layout de Muse (`partitions_muse.csv`): `nvs` 0x11000, `otadata` 0x1D000, `ota_0` 0x20000, `ota_1` 0x420000,
  `prod_data` 0x820000, `apps` 0x830000, `files` 0xA30000, `mg_queue` 0xE30000.
- Su `nvs` cae sobre el `nvsfactory` de Waveshare. `main/config_store.c:248-252` hace `ESP_ERROR_CHECK` si NVS
  no inicia (no auto-borra) → bucle de reinicio con datos ajenos.
- El SDK lo dice: "Coming from other firmware, erase the flash once before the first flash"
  (`esp32/devices/README.md:1382`); el Web Flasher hace ese borrado en la primera instalación.
- Secuencia: `erase-flash` una sola vez → `board.sh flash s3`. Después, `flash` normal conserva NVS (pairing).

## Primer flasheo y emparejamiento (2026-12-03) ✅

- `esptool erase-flash` (12 s) → `tools/muse/board.sh flash s3` (hash verificado).
- Arranque sano: `link.main: Muse Gadget starting`, `muse: board: Waveshare ESP32-S3-Touch-AMOLED-1.75C`,
  AXP2101 ok, CO5300 + CST9217 466×466, ES8311 + ES7210 (2 mics) con autotest de audio ok, PSRAM 8 MB octal.
  `SDK token: 48 chars, sha256 369b5a09`.
- Ruido benigno en el log: 2× `E gpio: isr service already installed`, `W co5300: 3Ah overwritten`,
  `W LV_USE_GESTURE_RECOGNITION disabled` (solo un dedo: relevante para gestos multitáctiles).
- Se anuncia como `MuseGadget-4812D4` (perfil `s3`; el `W175` es solo del perfil `s3-gadget`).
- Emparejado con la app (Developer mode → Add Device → botón superior). `chat.py --status`:
  `link.paired=true, state=Online`, hatch `Connected`, Wi-Fi conectado (2.4 GHz), batería 89 %.
- Leer el serial **sin reiniciar** durante el emparejamiento: captura de solo lectura (`AGENTS.md:441-461`);
  `tools/muse/monitor.py` resetea la placa.
- `tools/redact.py` es una librería, no un filtro de stdin; `monitor.py` y `chat.py` ya redactan.
- macOS no trae `timeout` (coreutils); no lo usar en scripts.

## Avatar (Koko) y voz (2026-12-03) ✅

- `tools/muse/avatar.py` pidió el avatar a mi Muse por la placa, lo verificó con sanitizers, compiló con
  la config de mi build (token incluido) y flasheó. Queda en `esp32/components/muse/avatar/` (gitignored);
  el CMake de `muse` lo usa si existe (`components/muse/CMakeLists.txt:182-187`).
- Editado a mano: cuernos negros (borde gris para que se vean en la AMOLED negra), ojos blancos con pupila
  2×2 que sigue la mirada, sin chaleco (función borrada: IDF compila con `-Werror=all`).
  Original en `muse_pixel.c.koko-original` (mismo directorio, ignorado).
- **Llamadas en vivo (`CONFIG_MUSE_REALTIME_VOICE`)**: mi VM responde **HTTP 404** a `POST /voice/realtime`
  → "MUSE DIDN'T TAKE THE CALL". No es la placa; la VM no tiene el servicio. Desactivado en el overlay.
- Ojo: mantener el botón = nota de voz; un toque corto = llamada (solo con REALTIME_VOICE).
- **Voz de respuestas con Edge TTS local** (gratis, API no oficial de Microsoft):
  - `tools/mi-gadget/tts_server.py` (aiohttp + edge-tts en `tools/mi-gadget/.venv`): `POST /tts?voice=…`
    con `X-TTS-Token`, limpia markdown/emojis, devuelve MP3 24 kHz mono 48 kbps en streaming.
  - `esp32/components/mi_tts/`: tarea propia (stack en PSRAM) que descarga a un stream buffer de 96 KB;
    el bucle de sesión lo vacía sin bloquear. Hook mínimo en `start_tts()` de `muse_chat_session.cpp`
    bajo `#if CONFIG_MI_TTS_ENABLE`; si el servidor falla, la respuesta queda en texto (probado).
  - URL y token en `esp32/sdkconfig.secrets`; voz `es-MX-DaliaNeural` en el overlay.
  - Medido: texto → primer audio ~1–2 s; 70 chars ≈ 31–36 KB de MP3 en ~2 s.
  - **La URL lleva la IP de la Mac grabada**: si cambia (DHCP), la voz cae a texto. Reservar IP en el router.
    La placa y la Mac deben estar en la misma red (la red de la malla, en otra subred, hacía NAT y no llegaba).
- Overlays: `tools/mi-gadget/apply-overlay.sh` los aplica al `sdkconfig` del build (los valores ya
  escritos ganan a `SDKCONFIG_DEFAULTS`); entiende `CONFIG_X=…` y `# CONFIG_X is not set`.
- Otros 4xx vistos en la VM: `POST /widgets/state` → 403 (sin efecto en el chat).

## Koko v3 y voz desde cualquier red (2026-12-03)

- Koko rehecho desde `muse_pixel.c.koko-original` para parecerse al retrato de la app: cara crema,
  ojos negros tipo cuenta con brillo, cuernos granate, chaleco abierto con marca tribal en el pecho,
  tatuajes claros en ambos brazos. La versión anterior (ojos blancos, sin chaleco) en `muse_pixel.c.koko-v2`.
- Vista previa sin placa: `tools/mi-gadget/.venv/bin/python esp32/tools/muse/make_gifs.py --src <muse_pixel.c> <dir>`
  (Pillow instalado en ese venv).
- **Voz fuera de casa:** `tools/mi-gadget/tts-worker/` (Cloudflare Worker, plan gratis), mismo contrato que
  `tts_server.py`. Ver su README.
  - Edge TTS exige `Sec-MS-GEC` **v2** (hash ofuscado, `edge_tts/drm.py` 7.4.2); portado a `src/drm.js` y
    comprobado contra Python con `test/drm_check.sh`. Si Microsoft lo cambia, regenerar desde edge-tts.
  - `mi_tts` acepta `https://` con `esp_crt_bundle_attach` (paquete CMN) y pila de 12 KB (TLS).
  - Un subdominio `workers.dev` nuevo tarda minutos en tener DNS y certificado (antes: handshake failure).
- La placa guarda hasta 8 redes Wi-Fi (`main/wifi_known.h:34`) y prueba la de mejor señal. Solo 2.4 GHz:
  en el hotspot del iPhone activar "Maximizar compatibilidad".

## Casa inteligente (2026-12-03)

- **Smart Life:** skill `gadget-tuya-cloud-devices` con clave de tuya.ai (prefijo AZ = openapi.tuyaus.com).
  La clave tiene que salir de la cuenta de **Smart Life**; la de la app Tuya es otra cuenta aunque sea el mismo correo.
  La API de usuario final **no manda infrarrojo** (ni escenas): los controles IR responden `success` pero no
  emiten nada. Para IR haría falta la API de desarrollador (iot.tuya.com).
- **La VM de Muse no tiene el túnel de Home Link**: solo `host0`, sin ruta a 10.42.0.0/24, y UDP saliente da
  `EPERM`. Lo que sí puede es invocar comandos de la placa (`device.discover`, …).
- **`lan.udp`** (`esp32/components/mi_lan/`): comando de la placa que manda UDP a la LAN y devuelve las respuestas.
  Solo subred propia o su broadcast, puertos de `CONFIG_MI_LAN_UDP_PORTS` (38899 = WiZ), ≤1 KB, ≤3 s, 2 a la vez.
  Se engancha con el punto de extensión de producto: variables `PRODUCT_CONTROL_*` en `esp32/CMakeLists.txt`
  (un `project_include.cmake` no sirve: `cmake/project.cmake:56-60` las pisa y la expansión temprana de
  requisitos no ve `CONFIG_*`). Núcleo probado en la Mac con `components/mi_lan/test/host_test.c`.
- **WiZ:** skill `skills/gadget-wiz-lights` (usa `lan.udp`); 3 focos ESP01_SHRGB1C_31, 2200–6500 K. Funciona con Muse ✅.
- **Fire TV:** compatible con la API de `gadget-insignia-fire-tv` (activación 8009 → 201, abre 8080). Muse no
  puede abrir TCP a la LAN: necesitaría un `lan.http` equivalente.
- **Android TV Polaroid:** señal Wi-Fi débil, se queda sin IP (0.0.0.0); tenía ADB por red (5555). Pendiente.
- macOS bloquea multicast SSDP desde la terminal (Errno 65, permiso de red local); `dns-sd` sí funciona.

## Panel en la placa: Focos, Enchufes, TV y Lupa (2026-12-04) ✅

Orden del tileview: última respuesta ← Koko → Focos → Enchufes → TV → Lupa → Ajustes
(`MI_HOME_TILES 4` en `muse_ui.c`). Código en `esp32/components/mi_home/`; lo privado (logo, CA del
Fire TV) va en `components/mi_home/private/`, ignorado por git, y se compila solo si existe.

- **Enchufes/barra (Tuya):** la placa no lleva claves; habla con el Worker (`/tuya/state`, `/tuya/set`,
  token `X-TTS-Token`). Claves y lista permitida son secretos del Worker (`TUYA_KEY_*`, `TUYA_DEVICES`).
  - Barra "con la tele" = `work_mode: "music"` **y** `video_mode: "multiple_colour"`; solo `video_mode` no hace nada.
  - Color: `colour_data` = `hhhhssssvvvv` en hex.
  - El slider de brillo debe estar siempre habilitado: un widget deshabilitado deja pasar el arrastre al tileview.
- **Infrarrojo (API de desarrollador, iot.tuya.com):** la de usuario final responde `success` sin emitir.
  - Requisitos del proyecto: suscribir **IR Control Hub**, quitar la lista blanca de IP (error 1114) y
    enlazar la cuenta de Smart Life. Secretos del Worker: `TUYA_DEV_ID`, `TUYA_DEV_SECRET`, `TUYA_IR`.
  - Firma: `HMAC-SHA256(secret, id + token + t + nonce + "MÉTODO\nsha256(body)\n\nruta")` en mayúsculas;
    los parámetros de la query van ordenados.
  - Códigos del catálogo (`raw/command`): volumen sí; HDMI, entradas y encendido de la lupa **no**.
  - Lo que sí funciona son los botones aprendidos en la app (controles DIY): se listan con
    `GET .../remotes/{id}/learning-codes` y se mandan con `POST .../learning-codes {"code"}`.
    El modo aprendizaje desde la API grabó ruido: mejor aprender en la app.
  - En la placa los toques IR no se deduplican en la cola (cada toque cuenta, p. ej. volumen).
- **TV (Fire TV):** API local del control (`8009` despierta → 201, luego HTTPS `8080` con `X-Api-Key` y el
  token del emparejado en `sdkconfig.secrets`). El certificado lo firma una raíz privada de Amazon:
  se valida contra ella (`private/firetv_ca.pem`) sin comprobar el nombre.
  - El 201 de 8009 llega como `ESP_ERR_HTTP_INCOMPLETE_DATA`: se juzga por el código.
  - Prime Video integrado = `com.amazon.firebat` (`com.amazon.avod` dice "no instalada").
  - "Cine": despierta la tele, focos en escena WiZ 18 al 30 % y barra con la tele.
- **Lupa:** solo IR con los botones aprendidos (Encendido, Apagado, Rojo, Magenta, Base y "Base lupa").
- **Logo:** bajo los pies de Koko; se oculta mientras hay texto o el medidor de voz.

## Página "Hoy" (2026-12-04) ✅

- Justo a la derecha de Koko: fecha y clima del Worker (`GET /clima`, Open-Meteo sin clave; lugar en el
  secreto `CLIMA_LATLON`, si no, la IP de quien pregunta) y un resumen de Muse.
- El resumen es un **turno de texto** (`muse_hatch_text_turn`, `muse_chat.h:196`): no se habla ni sale en la
  cara, pero queda en el chat de Muse. La respuesta se lee del eco `@chat` con un gancho agregado al SDK
  (`muse_hatch_console_set_tap`, `muse_chat_text.c`). `mi_home` no puede depender de `muse` (ciclo):
  `muse_ui.c` le pasa la función para preguntar.
- Se pide **una vez al día** desde las 7:00 (hora local que da `/clima`: `dia` y `minuto`) o con ↻; abrir la
  página no pregunta. Queda en NVS (`mi_today`: day, hhmm, txt) para que un reinicio no lo repita.
- Un turno de texto se rechaza mientras corre uno de voz ("BUSY…"): el de la mañana reintenta a los 5 min.
- Muse sí ve el correo (paquetes, pagos) pero no el calendario ("sin acceso").

## Voz: latencia (2026-12-04) ✅

- El primer turno tras un rato quieto esperaba a que la conexión vieja muriera. `mi_probe_connection()`
  hace ping si lleva ≥ 8 s sin recibir y reconecta si no hay respuesta en 1.5 s.
- El TTS reutiliza una conexión keep-alive y se precalienta (`GET /health`) al empezar el turno.
- Lo que queda (8–11 s hasta el texto) es del lado del servidor de Muse.

## Problemas y soluciones

- `gh repo fork owner/repo --clone --remote` falla en gh 2.106 ("`--remote` unsupported when a repository
  argument is provided"). `--clone` solo ya deja `origin` = fork y `upstream` = original.
