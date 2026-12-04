// mi-gadget: voz de las respuestas (Edge TTS) como Cloudflare Worker.
// Mismo contrato que tools/mi-gadget/tts_server.py, pero sin depender de la Mac:
//
//   POST /tts?voice=es-MX-DaliaNeural    cuerpo: texto UTF-8
//        cabecera X-TTS-Token: <token>   (secreto MI_TTS_TOKEN del Worker)
//        -> 200 audio/mpeg en streaming | 401 | 400 | 204 (nada que leer) | 502
//   GET  /health                         -> 200 "ok"
//   GET  /clima                          -> clima del dia (clima.js)
//
// Edge TTS no es una API oficial de Microsoft: puede dejar de funcionar sin aviso.
// No se registra el texto (puede ser privado).

import { handleClima } from "./clima.js";
import { handleTuya } from "./tuya.js";
import { TRUSTED_CLIENT_TOKEN, secMsGec } from "./drm.js";

const DEFAULT_VOICE = "es-MX-DaliaNeural";
const VOICE_RE = /^([a-z]{2,3})-([A-Z]{2})-([A-Za-z]+Neural)$/;
const MAX_BODY = 64 * 1024;
const MAX_CHARS = 4000;
const MAX_SSML_TEXT_BYTES = 4000;          // edge-tts parte en 4096 bytes
const IDLE_MS = 15000;                     // sin mensajes de Microsoft -> se corta
const CHROMIUM_FULL_VERSION = "143.0.3650.75";   // edge_tts/constants.py (7.4.2)
const CHROMIUM_MAJOR = CHROMIUM_FULL_VERSION.split(".")[0];
const WSS_BASE = "https://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1";

const EMOJI = /[\u{1F000}-\u{1FAFF}\u{2600}-\u{27BF}\u{FE0F}\u{200D}]/gu;

export function speakable(text) {
    let t = text.replace(/```[\s\S]*?```/g, " ");
    t = t.replace(/`([^`]*)`/g, "$1");
    t = t.replace(/!\[[^\]]*\]\([^)]*\)/g, " ");
    t = t.replace(/\[([^\]]+)\]\([^)]*\)/g, "$1");
    t = t.replace(/https?:\/\/\S+/g, " ");
    t = t.replace(/^\s{0,3}#{1,6}\s*/gm, "");
    t = t.replace(/^\s*[-*+]\s+/gm, "");
    t = t.replace(/(\*\*|__|\*|_|~~)/g, "");
    t = t.replace(EMOJI, "");
    // Caracteres que el servicio rechaza (edge_tts/text.py).
    t = t.replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F]/g, " ");
    t = t.replace(/\s+/g, " ").trim();
    return Array.from(t).slice(0, MAX_CHARS).join("");
}

const xmlEscape = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
const utf8Len = (s) => new TextEncoder().encode(s).length;

// Trozos de texto ya escapado que caben en un mensaje SSML, cortados en espacios.
export function chunks(text) {
    const out = [];
    let cur = "";
    for (const word of text.split(" ")) {
        const w = xmlEscape(word);
        const next = cur ? `${cur} ${w}` : w;
        if (utf8Len(next) <= MAX_SSML_TEXT_BYTES) {
            cur = next;
            continue;
        }
        if (cur) out.push(cur);
        cur = w;
        while (utf8Len(cur) > MAX_SSML_TEXT_BYTES) {     // una "palabra" gigante
            let cut = Math.floor(cur.length / 2);
            while (utf8Len(cur.slice(0, cut)) > MAX_SSML_TEXT_BYTES) cut = Math.floor(cut / 2);
            const amp = cur.lastIndexOf("&", cut);
            if (amp > 0 && cur.indexOf(";", amp) >= cut) cut = amp;   // no partir una entidad
            out.push(cur.slice(0, cut));
            cur = cur.slice(cut);
        }
    }
    if (cur) out.push(cur);
    return out;
}

const uuidHex = () => crypto.randomUUID().replace(/-/g, "");

function jsDate() {
    const d = new Date();
    const DAYS = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
    const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
    const p = (n) => String(n).padStart(2, "0");
    return `${DAYS[d.getUTCDay()]} ${MONTHS[d.getUTCMonth()]} ${p(d.getUTCDate())} ${d.getUTCFullYear()} `
        + `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())} GMT+0000 (Coordinated Universal Time)`;
}

function longVoice(voice) {
    const [, lang, region, name] = voice.match(VOICE_RE);
    return `Microsoft Server Speech Text to Speech Voice (${lang}-${region}, ${name})`;
}

async function openSocket() {
    const url = `${WSS_BASE}?TrustedClientToken=${TRUSTED_CLIENT_TOKEN}&ConnectionId=${uuidHex()}`
        + `&Sec-MS-GEC=${secMsGec(Date.now() / 1000)}&Sec-MS-GEC-Version=2-${CHROMIUM_FULL_VERSION}`;
    const muid = uuidHex().toUpperCase();
    const resp = await fetch(url, {
        headers: {
            Upgrade: "websocket",
            Pragma: "no-cache",
            "Cache-Control": "no-cache",
            Origin: "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold",
            "User-Agent": `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) `
                + `Chrome/${CHROMIUM_MAJOR}.0.0.0 Safari/537.36 Edg/${CHROMIUM_MAJOR}.0.0.0`,
            "Accept-Language": "en-US,en;q=0.9",
            Cookie: `muid=${muid};`,
        },
    });
    const ws = resp.webSocket;
    if (!ws) throw new Error(`edge: HTTP ${resp.status} sin websocket`);
    ws.accept();
    return ws;
}

// Sintetiza un trozo y entrega el MP3 por partes. Termina con turn.end.
async function* synthChunk(escapedText, voice) {
    const ws = await openSocket();
    const queue = [];
    let wake = null;
    const push = (item) => { queue.push(item); if (wake) { wake(); wake = null; } };
    ws.addEventListener("message", (ev) => push({ data: ev.data }));
    ws.addEventListener("close", () => push({ closed: true }));
    ws.addEventListener("error", () => push({ closed: true, error: true }));

    ws.send(`X-Timestamp:${jsDate()}\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n`
        + '{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false",'
        + '"wordBoundaryEnabled":"false"},"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}}\r\n');
    ws.send(`X-RequestId:${uuidHex()}\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:${jsDate()}Z\r\nPath:ssml\r\n\r\n`
        + "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'>"
        + `<voice name='${longVoice(voice)}'><prosody pitch='+0Hz' rate='+0%' volume='+0%'>`
        + `${escapedText}</prosody></voice></speak>`);

    try {
        for (;;) {
            if (!queue.length) {
                let timer;
                const idle = new Promise((_, rej) => { timer = setTimeout(() => rej(new Error("edge: sin respuesta")), IDLE_MS); });
                const more = new Promise((res) => { wake = res; });
                try { await Promise.race([more, idle]); } finally { clearTimeout(timer); }
            }
            const item = queue.shift();
            if (item.closed) throw new Error("edge: conexión cerrada antes de turn.end");
            if (typeof item.data === "string") {
                if (item.data.includes("Path:turn.end")) return;
                continue;
            }
            const buf = new Uint8Array(item.data);
            if (buf.length < 2) continue;
            const hlen = (buf[0] << 8) | buf[1];
            const header = new TextDecoder().decode(buf.subarray(2, 2 + hlen));
            if (!header.includes("Path:audio")) continue;
            const audio = buf.subarray(2 + hlen);
            if (audio.length) yield audio;
        }
    } finally {
        try { ws.close(1000, "done"); } catch { /* ya cerrado */ }
    }
}

async function* synth(text, voice) {
    for (const part of chunks(text)) yield* synthChunk(part, voice);
}

function sameToken(a, b) {
    const enc = new TextEncoder();
    const x = enc.encode(a), y = enc.encode(b);
    if (x.length !== y.length) return false;
    return crypto.subtle.timingSafeEqual(x, y);
}

async function readBody(req) {
    const reader = req.body?.getReader();
    if (!reader) return "";
    const parts = [];
    let n = 0;
    for (;;) {
        const { done, value } = await reader.read();
        if (done) break;
        n += value.length;
        if (n > MAX_BODY) { await reader.cancel(); break; }
        parts.push(value);
    }
    const all = new Uint8Array(Math.min(n, MAX_BODY));
    let o = 0;
    for (const p of parts) { all.set(p.subarray(0, all.length - o), o); o += p.length; }
    return new TextDecoder().decode(all);
}

export default {
    async fetch(req, env, ctx) {
        const url = new URL(req.url);
        if (url.pathname === "/health") return new Response("ok");
        const isTuya = url.pathname.startsWith("/tuya/");
        const isClima = url.pathname === "/clima";
        if (url.pathname !== "/tts" && !isTuya && !isClima) return new Response("not found", { status: 404 });

        const token = env.MI_TTS_TOKEN || "";
        if (!token) return new Response("server sin token", { status: 500 });   // nunca abierto al público
        if (!sameToken(req.headers.get("X-TTS-Token") || "", token)) return new Response("token", { status: 401 });
        if (isTuya) return handleTuya(req, env, url);
        if (isClima) return handleClima(req, env);
        if (req.method !== "POST") return new Response("method", { status: 405 });

        const voice = url.searchParams.get("voice") || DEFAULT_VOICE;
        if (!VOICE_RE.test(voice)) return new Response("voice", { status: 400 });
        const text = speakable(await readBody(req));
        if (!text) return new Response(null, { status: 204 });

        const t0 = Date.now();
        const it = synth(text, voice);
        // Espera el primer audio antes de responder: si Microsoft falla, la placa
        // recibe un error HTTP y deja la respuesta en texto.
        let first;
        try {
            first = await it.next();
        } catch (e) {
            console.log(`edge falló antes del audio: ${e.message}`);
            return new Response("edge", { status: 502 });
        }
        if (first.done) return new Response("edge sin audio", { status: 502 });

        const { readable, writable } = new TransformStream();
        const w = writable.getWriter();
        ctx.waitUntil((async () => {
            let sent = 0;
            try {
                await w.write(first.value);
                sent += first.value.length;
                for await (const a of it) { await w.write(a); sent += a.length; }
                await w.close();
                console.log(`${text.length} chars -> ${sent} bytes MP3 en ${(Date.now() - t0) / 1000}s`);
            } catch (e) {
                console.log(`edge falló tras ${sent} bytes: ${e.message}`);
                await w.abort(e).catch(() => {});
            }
        })());
        return new Response(readable, { headers: { "Content-Type": "audio/mpeg", "Cache-Control": "no-store" } });
    },
};
