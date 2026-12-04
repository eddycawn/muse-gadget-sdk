// mi-gadget: clima del día para la página "Hoy" de la placa (Open-Meteo, sin clave).
//
//   GET /clima  (con X-TTS-Token)  -> {"fecha","dia","minuto","ahora","sensacion","max","min","lluvia","cielo"}
//   dia = AAAA-MM-DD y minuto = minutos desde la medianoche, en la hora local del lugar.
//
// El lugar sale del secreto CLIMA_LATLON ("lat,lon"); si no hay, de la IP de quien
// pregunta (request.cf). Textos sin acentos: las fuentes de la placa solo traen ASCII.

const DIAS = ["domingo", "lunes", "martes", "miercoles", "jueves", "viernes", "sabado"];
const MESES = ["ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"];

// Códigos WMO de Open-Meteo.
function cielo(code) {
    if (code === 0) return "Despejado";
    if (code <= 2) return "Algo nublado";
    if (code === 3) return "Nublado";
    if (code <= 48) return "Neblina";
    if (code <= 57) return "Llovizna";
    if (code <= 67) return "Lluvia";
    if (code <= 77) return "Nieve";
    if (code <= 82) return "Chubascos";
    if (code <= 86) return "Nieve";
    return "Tormenta";
}

function lugar(req, env) {
    const m = /^\s*(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)\s*$/.exec(env.CLIMA_LATLON || "");
    if (m) return [m[1], m[2]];
    const cf = req.cf || {};
    if (cf.latitude && cf.longitude) return [cf.latitude, cf.longitude];
    return null;
}

export async function handleClima(req, env) {
    const ll = lugar(req, env);
    if (!ll) return Response.json({ error: "sin lugar" }, { status: 500 });
    const q = new URLSearchParams({
        latitude: ll[0], longitude: ll[1], timezone: "auto", forecast_days: "1",
        current: "temperature_2m,apparent_temperature,weather_code",
        daily: "temperature_2m_max,temperature_2m_min,precipitation_probability_max",
    });
    const r = await fetch(`https://api.open-meteo.com/v1/forecast?${q}`, { cf: { cacheTtl: 600 } });
    if (!r.ok) return Response.json({ error: `open-meteo ${r.status}` }, { status: 502 });
    const j = await r.json();
    const c = j.current || {}, d = j.daily || {};
    const local = new Date(Date.now() + (j.utc_offset_seconds || 0) * 1000);
    const round = (n) => (typeof n === "number" ? Math.round(n) : null);
    return Response.json({
        fecha: `${DIAS[local.getUTCDay()]} ${local.getUTCDate()} ${MESES[local.getUTCMonth()]}`,
        dia: local.toISOString().slice(0, 10),
        minuto: local.getUTCHours() * 60 + local.getUTCMinutes(),
        ahora: round(c.temperature_2m),
        sensacion: round(c.apparent_temperature),
        max: round(d.temperature_2m_max && d.temperature_2m_max[0]),
        min: round(d.temperature_2m_min && d.temperature_2m_min[0]),
        lluvia: round(d.precipitation_probability_max && d.precipitation_probability_max[0]),
        cielo: cielo(c.weather_code),
    });
}
