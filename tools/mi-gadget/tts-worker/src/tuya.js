// mi-gadget: puente mínimo placa -> Tuya (API end-user, clave sk-…).
//
// Las claves y la lista de equipos viven SOLO como secretos del Worker:
//   TUYA_KEY_SMARTLIFE, TUYA_KEY_TUYA  claves Bearer de cada cuenta
//   TUYA_DEVICES                       JSON con la lista permitida, por ejemplo
//     [{"k":"laptop","label":"Laptop","acct":"smartlife","dev":"<id>","code":"switch_1"},
//      {"k":"barra","label":"Barra TV","acct":"tuya","dev":"<id>","kind":"light"}]
// La placa solo puede leer y cambiar lo que está en esa lista: encendido de
// cada enchufe y, en la barra, encendido, sincronía con la tele y color.

const BASE = "https://openapi.tuyaus.com";

// ---- Infrarrojo: API de desarrollador (proyecto de iot.tuya.com) -----------------
// Secretos: TUYA_DEV_ID, TUYA_DEV_SECRET y TUYA_IR, JSON con el emisor y los
// botones permitidos:
//   {"hub":"<id del emisor>","keys":[{"k":"tv_power","label":"TV","remote":"<id>",
//     "cat":2,"key_id":1,"key":"On/Off"}, ...]}
// o, para un botón aprendido en la app: {"k":..,"remote":"<control DIY>","code":"<señal>"}

let devToken = null;   // {token, until} en memoria del isolate

async function sha256hex(text) {
    const d = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
    return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

async function hmacUpper(secret, text) {
    const key = await crypto.subtle.importKey("raw", new TextEncoder().encode(secret),
                                              { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
    const sig = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(text));
    return [...new Uint8Array(sig)].map((b) => b.toString(16).padStart(2, "0")).join("").toUpperCase();
}

async function devCall(env, method, path, body, useToken = true) {
    const id = env.TUYA_DEV_ID || "", secret = env.TUYA_DEV_SECRET || "";
    if (!id || !secret) throw new Error("sin credenciales de desarrollador");
    let token = "";
    if (useToken) {
        if (!devToken || Date.now() > devToken.until) {
            const r = await devCall(env, "GET", "/v1.0/token?grant_type=1", null, false);
            devToken = { token: r.access_token, until: Date.now() + (r.expire_time - 60) * 1000 };
        }
        token = devToken.token;
    }
    const raw = body ? JSON.stringify(body) : "";
    const t = String(Date.now()), nonce = crypto.randomUUID().replace(/-/g, "");
    const sts = [method, await sha256hex(raw), "", path].join("\n");
    const sign = await hmacUpper(secret, id + token + t + nonce + sts);
    const headers = { client_id: id, sign, t, nonce, sign_method: "HMAC-SHA256", "Content-Type": "application/json" };
    if (token) headers.access_token = token;
    const res = await fetch(BASE + path, { method, headers, body: raw || undefined });
    const j = await res.json().catch(() => ({}));
    if (!res.ok || j.success === false) {
        if (j.code === 1010) devToken = null;   // token vencido: el próximo pide otro
        throw new Error(`tuya-dev ${res.status} ${j.code || ""} ${j.msg || ""}`.trim());
    }
    return j.result;
}

function irConfig(env) {
    try {
        const c = JSON.parse(env.TUYA_IR || "{}");
        return { hub: c.hub || "", keys: Array.isArray(c.keys) ? c.keys : [] };
    } catch {
        return { hub: "", keys: [] };
    }
}

async function pressIr(env, k) {
    const c = irConfig(env);
    const it = c.keys.find((x) => x.k === k);
    if (!it || !c.hub) return null;
    // "repeat": la misma tecla varias veces (p. ej. Entrada x2: abre el menú y avanza).
    const times = Math.min(Math.max(Number(it.repeat) || 1, 1), 4);
    for (let i = 0; i < times; i++) {
        if (i) await new Promise((r) => setTimeout(r, Number(it.gap_ms) || 1500));
        if (it.code) {
            // Botón aprendido en la app (control DIY): se manda la señal grabada.
            await devCall(env, "POST", `/v2.0/infrareds/${c.hub}/remotes/${it.remote}/learning-codes`,
                          { code: it.code });
        } else {
            await devCall(env, "POST", `/v2.0/infrareds/${c.hub}/remotes/${it.remote}/raw/command`,
                          { category_id: it.cat, key_id: it.key_id, key: it.key });
        }
    }
    return { status: 200, msg: "ok" };
}

function keyFor(env, acct) {
    if (acct === "smartlife") return env.TUYA_KEY_SMARTLIFE || "";
    if (acct === "tuya") return env.TUYA_KEY_TUYA || "";
    return "";
}

function items(env) {
    try {
        const list = JSON.parse(env.TUYA_DEVICES || "[]");
        return Array.isArray(list) ? list : [];
    } catch {
        return [];
    }
}

async function tuya(env, acct, method, path, body) {
    const key = keyFor(env, acct);
    if (!key) throw new Error(`sin clave para ${acct}`);
    const r = await fetch(BASE + path, {
        method,
        headers: { Authorization: `Bearer ${key}`, "Content-Type": "application/json" },
        body: body ? JSON.stringify(body) : undefined,
    });
    const j = await r.json().catch(() => ({}));
    if (!r.ok || j.success === false) throw new Error(`tuya ${r.status} ${j.code || ""} ${j.msg || ""}`.trim());
    return j.result;
}

function parseColour(s) {
    if (typeof s !== "string" || !/^[0-9a-f]{12}$/i.test(s)) return null;
    return { h: parseInt(s.slice(0, 4), 16), s: parseInt(s.slice(4, 8), 16), v: parseInt(s.slice(8, 12), 16) };
}

const hex4 = (n) => Math.max(0, Math.min(0xffff, n | 0)).toString(16).padStart(4, "0");

async function state(env) {
    const list = items(env);
    const devs = [...new Map(list.map((it) => [it.dev, it])).values()];
    const details = new Map();
    await Promise.all(devs.map(async (it) => {
        try {
            details.set(it.dev, await tuya(env, it.acct, "GET", `/v1.0/end-user/devices/${it.dev}/detail`));
        } catch (e) {
            console.log(`detalle ${it.k}: ${e.message}`);
        }
    }));
    return list.map((it) => {
        const d = details.get(it.dev);
        const p = (d && d.properties) || {};
        const online = !!(d && d.online !== false);
        if (it.kind === "light") {
            const c = parseColour(p.colour_data) || { h: 0, s: 0, v: 1000 };
            return {
                k: it.k, label: it.label, kind: "light", online,
                on: p.switch_led === true,
                // Así lo deja la app Tuya al seguir la tele: modo "music" + video multicolor.
                sync: p.work_mode === "music" && typeof p.video_mode === "string" && p.video_mode !== "nor_closed",
                h: c.h, s: c.s, v: c.v,
            };
        }
        return { k: it.k, label: it.label, kind: "switch", online, on: p[it.code] === true };
    });
}

async function set(env, body) {
    if (body.press === true) {
        return (await pressIr(env, body.k)) || { status: 404, msg: "boton fuera de la lista" };
    }
    const it = items(env).find((x) => x.k === body.k);
    if (!it) return { status: 404, msg: "equipo fuera de la lista" };
    const props = {};
    if (it.kind === "light") {
        if (typeof body.on === "boolean") props.switch_led = body.on;
        if (typeof body.sync === "boolean") {
            props.video_mode = body.sync ? "multiple_colour" : "nor_closed";
            props.work_mode = body.sync ? "music" : "colour";
            if (body.sync) props.switch_led = true;
        }
        if (body.h !== undefined) {
            const h = Number(body.h), s = Number(body.s ?? 1000), v = Number(body.v ?? 1000);
            if (![h, s, v].every(Number.isFinite) || h < 0 || h > 360 || s < 0 || s > 1000 || v < 10 || v > 1000) {
                return { status: 400, msg: "color" };
            }
            props.video_mode = "nor_closed";
            props.work_mode = "colour";
            props.colour_data = hex4(h) + hex4(s) + hex4(v);
            props.switch_led = true;
        }
    } else if (typeof body.on === "boolean") {
        props[it.code] = body.on;
    }
    if (!Object.keys(props).length) return { status: 400, msg: "nada que cambiar" };
    await tuya(env, it.acct, "POST", `/v1.0/end-user/devices/${it.dev}/shadow/properties/issue`,
               { properties: JSON.stringify(props) });
    return { status: 200, msg: "ok" };
}

// /tuya/state (GET) y /tuya/set (POST {k, on | sync | h,s,v} o {k, press:true} para
// un botón infrarrojo). El token ya se revisó.
export async function handleTuya(req, env, url) {
    try {
        if (url.pathname === "/tuya/state" && req.method === "GET") {
            return Response.json({ items: await state(env) });
        }
        if (url.pathname === "/tuya/set" && req.method === "POST") {
            const body = await req.json().catch(() => null);
            if (!body || typeof body.k !== "string") return new Response("body", { status: 400 });
            const r = await set(env, body);
            return Response.json({ ok: r.status === 200, msg: r.msg }, { status: r.status });
        }
        return new Response("not found", { status: 404 });
    } catch (e) {
        console.log(`tuya: ${e.message}`);
        return Response.json({ ok: false, msg: "tuya" }, { status: 502 });
    }
}
