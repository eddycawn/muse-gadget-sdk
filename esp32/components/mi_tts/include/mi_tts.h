#pragma once

/*
 * mi-gadget: voz de las respuestas con un servidor TTS local.
 *
 * mi_tts_start() lanza la descarga del MP3 en una tarea propia y vuelve de
 * inmediato; el bucle de la sesión (hatch_task, cada 2 ms) recoge lo que haya
 * con mi_tts_read() sin bloquearse, y suelta el trabajo con mi_tts_release()
 * cuando termina o se cancela el turno. El trabajo se libera cuando lo sueltan
 * los dos lados (la tarea y quien lo pidió).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mi_tts_job mi_tts_job_t;

typedef enum {
    MI_TTS_MORE,     /* sigue llegando audio (o todavía no empieza) */
    MI_TTS_DONE,     /* llegó todo y ya no queda nada por leer */
    MI_TTS_FAILED,   /* el servidor falló o no respondió */
} mi_tts_state_t;

/* true si el build tiene la voz activada y una URL configurada. */
bool mi_tts_enabled(void);

/* Empieza a pedir el audio de `text` (len bytes, UTF-8). NULL si está
 * desactivado o no hay memoria: entonces la respuesta queda en texto. */
mi_tts_job_t *mi_tts_start(const char *text, size_t len);

/* Abre ya la conexión con el servidor (en otra tarea) para que la próxima
 * respuesta no espere el handshake TLS. Se llama al empezar un turno. */
void mi_tts_prewarm(void);

/* Copia hasta `max` bytes de MP3 a `dst` sin bloquear. */
size_t mi_tts_read(mi_tts_job_t *job, uint8_t *dst, size_t max, mi_tts_state_t *state);

/* Cancela (si sigue descargando) y suelta el trabajo. Acepta NULL. */
void mi_tts_release(mi_tts_job_t *job);

#ifdef __cplusplus
}
#endif
