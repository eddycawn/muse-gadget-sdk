---
name: gadget-wiz-lights
description: >-
  Control WiZ Wi-Fi bulbs and lights (Signify/Philips WiZ) on the home network through Muse
  Home Link with their local UDP JSON API on port 38899: discovery, state, on/off, brightness,
  white temperature, RGB color and built-in scenes. No cloud account or key needed.
---

# WiZ Lights: Power, Brightness, White, Color and Scenes

Use this skill when the user asks to control WiZ bulbs, strips or lamps that are on the same LAN
as the Home Link device. It does not use the WiZ cloud or app account.

## Identify the Device

- WiZ lights answer UDP JSON on port **38899**. Each request is one datagram
  `{"method": "<name>", "params": {...}}`; the reply is one JSON datagram from the light's port
  38899 with a `result` object (or an `error` object).
- Discover by sending `{"method":"getPilot","params":{}}` to the LAN broadcast address (for
  example `255.255.255.255:38899`) and collecting replies for 2–3 seconds. Each reply's source
  address is a light; `result.mac` identifies it across IP changes.
- `getSystemConfig` returns `moduleName` (the model, for example `ESP01_SHRGB1C_31`),
  `fwVersion`, `homeId` and `roomId`. In the module name, `RGB` means color plus tunable white,
  `TW` tunable white only and `DW` dimmable only. Do not send color to a `TW`/`DW` light or
  temperature to a `DW` light.
- `getModelConfig` (newer firmware) returns `cctRange`; its first and last values are the
  supported white range in kelvin (for example `[2200, …, 6500]`). Without it, assume 2200–6500 K.
- The app's room names are not available locally. Lights that share a `roomId` are in the same
  app room; ask the user to name each light (by blinking it, see below) and remember the
  mapping by MAC.

## Prerequisites

Read and follow the Home Link networking and safety rules in `~/docs/devices/home_link.md`.

Pick the transport first:

- **`lan.udp` device command (preferred when listed).** If the Home Link device's
  `link.register` lists `lan.udp`, use it for every request: the device sends the datagram on
  its own LAN and returns the replies, so it works even when your environment cannot open UDP
  sockets (`Operation not permitted`) or has no route to the home network.
  - Unicast: `lan.udp {"host": "<light-ip>", "port": 38899, "payload": "<JSON request as a
    string>"}`.
  - Discovery: `lan.udp {"broadcast": true, "port": 38899, "payload":
    "{\"method\":\"getPilot\",\"params\":{}}", "timeout_ms": 2000}`.
  - Result: `{"ok": true, "to": "ip:port", "replies": [{"from": "ip:38899", "payload":
    "<reply JSON as a string>"}]}`. Parse each `payload` as JSON. An empty `replies` list
    means no answer within `timeout_ms` (default 1500, max 3000).
  - It refuses hosts outside the device's subnet and ports other than the allowed ones
    (`ok: false`, `error.code` `refused`); do not retry those.
- **Direct UDP sockets** (only if your environment can reach the LAN through the tunnel).
  Unicast UDP goes through the device's NAPT. A reply only gets back from the address and
  port last sent to from that source port, so use **one source port per light**, or send the
  broadcast from a port and keep using that relay port for the replies while it lives (120 s
  after the last send).
- The local API is unauthenticated: never expose it outside the home network.

## Workflow

1. Discover or reuse known lights (by MAC), then read `getPilot` for each target. `result`
   holds `state` (bool), `dimming` (10–100 %), and either `temp` (kelvin), `r`/`g`/`b`
   (0–255, plus `c`/`w` white channels) or `sceneId` with optional `speed`.
2. Send `setPilot` with only the requested fields:
   - On / off: `{"state": true}` or `{"state": false}`.
   - Brightness: `{"dimming": N}` with N an integer 10–100. Use `state:false` for off, not 0.
   - White: `{"temp": K}` clamped to the light's range; you may add `dimming`.
   - Color: `{"r": R, "g": G, "b": B}` 0–255 (not all zero); you may add `dimming`. Plain
     color names map to RGB (red 255,0,0; warm orange 255,120,0; purple 160,0,255…).
   - Scene: `{"sceneId": ID}` from the table below; dynamic scenes accept `speed` 10–200.
   Setting a scene, temperature or color replaces the previous mode.
3. For "a bit brighter/dimmer", change `dimming` by about 20 points (or the stated amount),
   clamped to 10–100.
4. For a group ("the living room", "all the lights"), send to each light in turn with a short
   pause; do not flood the network.
5. To identify a light the user can't name, briefly set it to a distinct color or blink it
   (`state` off/on once), then restore the exact previous pilot values.

## Scenes

1 Ocean · 2 Romance · 3 Sunset · 4 Party · 5 Fireplace · 6 Cozy · 7 Forest · 8 Pastel colors ·
9 Wake up · 10 Bedtime · 11 Warm white · 12 Daylight · 13 Cool white · 14 Night light · 15 Focus ·
16 Relax · 17 True colors · 18 TV time · 19 Plant growth · 20 Spring · 21 Summer · 22 Fall ·
23 Deep dive · 24 Jungle · 25 Mojito · 26 Club · 27 Christmas · 28 Halloween · 29 Candlelight ·
30 Golden white · 31 Pulse · 32 Steampunk. White-only models support only the white scenes
(9–15, 29, 30 and similar); a light refuses an unsupported scene.

## Verify the Result

- `{"result":{"success":true}}` means the light accepted the command. Read `getPilot` again
  about one second later and compare the requested fields before reporting success.
- No reply within ~1.5 s: retry once; then report the light as unreachable (it may be powered
  off at the wall switch, which WiZ cannot override).

## Limits

- Local LAN only, through Home Link: it does not work when the Home Link device is on another
  network than the lights.
- No firmware updates, factory reset, Wi-Fi changes, schedules, cloud rooms or account actions
  (`setSystemConfig`, `reset`, `reboot`, `registration` with new values are out of scope).
- Rapid sequences (strobe effects) are not supported; use a dynamic scene instead.

## Sources

- [pywizlight](https://github.com/sbidy/pywizlight): local UDP protocol, pilot fields and scene IDs.
- Checked on ESP01_SHRGB1C_31 bulbs, firmware 1.35.0: `getPilot`, `getSystemConfig`,
  `getModelConfig` (`cctRange` 2200–6500) and `setPilot` with `dimming`, `temp`, `r`/`g`/`b` and
  `sceneId`, each read back.
