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

// /tuya/state (GET) y /tuya/set (POST {k, on | sync | h,s,v}). El token ya se revisó.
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
