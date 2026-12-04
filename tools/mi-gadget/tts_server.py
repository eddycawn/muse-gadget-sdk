#!/usr/bin/env python3
"""Servidor local de voz (Edge TTS) para mi-gadget.

La placa manda el texto de cada respuesta de Muse por POST y recibe MP3 en
streaming, que su decodificador (minimp3) reproduce por la bocina.

    POST /tts?voice=es-MX-DaliaNeural      cuerpo: texto UTF-8
         cabecera X-TTS-Token: <token>     (si el servidor tiene token)
         -> 200 audio/mpeg (chunked)
    GET  /health                           -> 200 "ok"

Edge TTS usa el servicio de voz de Microsoft Edge: gratis, pero NO es una API
oficial y puede dejar de funcionar sin aviso.

Uso:
    tools/mi-gadget/.venv/bin/python tools/mi-gadget/tts_server.py [--port 5002]

El token se lee de MI_TTS_TOKEN o de la línea CONFIG_MI_TTS_TOKEN="..." de
esp32/sdkconfig.secrets (ignorado por git). Nunca se imprime.
"""

from __future__ import annotations

import argparse
import hmac
import logging
import os
import re
import time
from pathlib import Path

import edge_tts
from aiohttp import web

ROOT = Path(__file__).resolve().parents[2]
SECRETS = ROOT / "esp32" / "sdkconfig.secrets"
DEFAULT_VOICE = "es-MX-DaliaNeural"
MAX_CHARS = 4000            # una respuesta larga no debe tardar minutos
VOICE_RE = re.compile(r"^[a-z]{2,3}-[A-Z]{2}-[A-Za-z]+Neural$")

log = logging.getLogger("mi_tts")


def load_token() -> str:
    tok = os.environ.get("MI_TTS_TOKEN", "")
    if tok:
        return tok
    try:
        for line in SECRETS.read_text(encoding="utf-8").splitlines():
            m = re.match(r'^CONFIG_MI_TTS_TOKEN="([^"]*)"$', line.strip())
            if m:
                return m.group(1)
    except FileNotFoundError:
        pass
    return ""


# Markdown, enlaces y emojis no se leen bien en voz alta.
_EMOJI = re.compile("[\U0001F000-\U0001FAFF\U00002600-\U000027BF\U0001F900-\U0001F9FF️‍]")


def speakable(text: str) -> str:
    t = re.sub(r"```.*?```", " ", text, flags=re.S)          # bloques de código
    t = re.sub(r"`([^`]*)`", r"\1", t)
    t = re.sub(r"!\[[^\]]*\]\([^)]*\)", " ", t)               # imágenes
    t = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", t)            # [texto](url) -> texto
    t = re.sub(r"https?://\S+", " ", t)
    t = re.sub(r"^\s{0,3}#{1,6}\s*", "", t, flags=re.M)       # encabezados
    t = re.sub(r"^\s*[-*+]\s+", "", t, flags=re.M)            # viñetas
    t = re.sub(r"(\*\*|__|\*|_|~~)", "", t)
    t = _EMOJI.sub("", t)
    t = re.sub(r"\s+", " ", t).strip()
    return t[:MAX_CHARS]


async def health(_req: web.Request) -> web.Response:
    return web.Response(text="ok")


async def tts(req: web.Request) -> web.StreamResponse:
    token = req.app["token"]
    if token and not hmac.compare_digest(req.headers.get("X-TTS-Token", ""), token):
        return web.Response(status=401, text="token")
    voice = req.query.get("voice", DEFAULT_VOICE)
    if not VOICE_RE.match(voice):
        return web.Response(status=400, text="voice")
    raw = await req.content.read(64 * 1024)
    text = speakable(raw.decode("utf-8", "replace"))
    if not text:
        return web.Response(status=204)

    t0 = time.monotonic()
    resp = web.StreamResponse(status=200, headers={"Content-Type": "audio/mpeg"})
    resp.enable_chunked_encoding()
    await resp.prepare(req)
    sent = 0
    first = None
    try:
        async for chunk in edge_tts.Communicate(text, voice).stream():
            if chunk["type"] == "audio":
                if first is None:
                    first = time.monotonic() - t0
                await resp.write(chunk["data"])
                sent += len(chunk["data"])
    except Exception as e:  # la placa ya recibió 200: cortar el stream es la señal de error
        log.warning("edge-tts falló tras %d bytes: %s", sent, type(e).__name__)
        raise
    await resp.write_eof()
    # Sin el texto en el log: puede ser privado.
    log.info("%s %d chars -> %d bytes MP3, primer audio %.2fs, total %.2fs",
             req.remote, len(text), sent, first or 0, time.monotonic() - t0)
    return resp


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=5002)
    args = ap.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(message)s")
    app = web.Application(client_max_size=64 * 1024)
    app["token"] = load_token()
    app.router.add_get("/health", health)
    app.router.add_post("/tts", tts)
    log.info("mi_tts en %s:%d, token %s", args.host, args.port, "activo" if app["token"] else "SIN TOKEN")
    web.run_app(app, host=args.host, port=args.port, print=None)


if __name__ == "__main__":
    main()
