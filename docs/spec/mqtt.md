# Target design: MQTT

Redesigned contract (legacy: `docs/mqtt-legacy.md`, not preserved). The
shared `mqtt_link` owns the connection, the life cycle, discovery and the
`sys/*` and `debug/*` topics; `mqtt_bridge` here adds the heat pump and sensor
topics, payloads, commands and entities.

## Conventions
- Base topic `B` = `mqtt.base_topic` (default `e4m/{host}`, `{host}` = hostname).
- Payloads are JSON (UTF-8) unless stated. Numbers are numbers, booleans are
  booleans, enums are lower-case tokens. Temperatures in C.
- Client id = hostname. Keepalive 30 s. Clean session. Commands QoS 1, state
  QoS 0 retained, availability QoS 1 retained.
- Transport: TCP, or TLS with `mqtt.tls` (`e4x-modules/docs/mqtt-tls.md`). The
  broker's certificate and name are always verified.
- Max payload we publish: 3 KB (discovery; the climate document alone needs
  more than 2 KB with the longest base topic, hostname and prefix) / 512 B
  (state). Max command we accept: 512 B, longer is dropped and counted; the
  bridge task logs one WARN line with the count (never the payload), at most
  one per 10 s.
- Never block: connect/reconnect is event-driven (`NET_STA_UP` starts, esp-mqtt
  auto-reconnects with its own backoff 2-30 s). No retries inside handlers.

## Tokens (shared with REST)
| Field | Tokens |
|---|---|
| `power` | `on`, `off` |
| `mode` | `auto`, `cool`, `dry`, `fan`, `heat` (`heat` only if `unit.heat_supported`) |
| `fan` | `auto`, `quiet`, `1`, `2`, `3`, `4` |
| `vane` | `auto`, `1`..`5`, `swing` |
| `wide_vane` | `ll`, `l`, `c`, `r`, `rr`, `split`, `swing` (wire `<<`,`<`,`\|`,`>`,`>>`,`<>`,`SWING`) |
| `setpoint` | number, C, within `[min_c, max_c]`, multiple of `step` |
Input tokens are case-insensitive; output tokens are always lower case.

## Topics
| Topic | Dir | Retain | Payload |
|---|---|---|---|
| `B/availability` | pub | yes | `online` / `offline` (LWT = `offline`) |
| `B/hvac/state` | pub | yes | see below |
| `B/hvac/set` | sub | - | partial settings patch |
| `B/hvac/result` | pub | no | outcome of each accepted-for-processing command |
| `B/hvac/remote_temp` | sub | - | number (C, 10..41), or `{"temp":21.5}`, or empty/`null` to clear; accepted while the unit link is down too (below) |
| `B/env/availability` | pub | yes | `online` / `offline` for the SENSOR (device LWT covers the device) |
| `B/env/state` | pub | yes | environment reading, versioned contract |
| `B/sys/state` | pub | yes | device info |
| `B/sys/set` | sub | - | `{"reboot":true}` and debug toggles (below) |
| `env.out_topic` | sub | - | outdoor temperature, only when `env.out_src` is `mqtt`; a foreign topic, not under `B` (below) |
| `B/debug/log` | pub | no | log lines (text) while `debug.mqtt_log` on |
| `B/debug/packets` | pub | no | `{"dir":"tx","hex":"fc 5a ...","t":123456}` while `debug.packets` on |

### `B/hvac/state`
```json
{"link":true,"power":"on","mode":"cool","setpoint":22.0,"fan":"auto",
 "vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,
 "operating":true,"compressor_hz":30,"remote_active":false}
```
Published immediately when any setting, `link`, or `operating` changes;
`room_temp`/`compressor_hz` changes are coalesced to at most one publish per
30 s. Re-published every 60 s as a heartbeat. When the unit is not connected
`{"link":false}` plus the last known values with `"stale":true`.

`remote_temp` is accepted while `link` is false: the value is held (until
`unit.remote_temp_timeout_s` passes without a new one) and sent once the unit
is connected again. `remote_active` reflects the host's wish, so it is true
from the moment the value was accepted, also before anything reached the unit.

A `remote_temp` number outside 10..41 C is rejected exactly as REST does, never
clamped, and answered on `B/hvac/result` with `range`. The value already
active stays and its timeout is not restarted, so a sensor stuck at -127 ends
in the normal fallback to the unit's own sensor.

### `B/hvac/set`
Any subset of `power, mode, setpoint, fan, vane, wide_vane`. Example
`{"power":"on","mode":"heat","setpoint":21}`. Unknown keys are ignored. Any
invalid value rejects the **whole** message (no partial application).

### `B/hvac/result`
`{"id":17,"ok":true}` or `{"id":17,"ok":false,"error":"range"}`. Errors:
`json` (unparsable), `invalid`, `range`, `unsupported`, `link`, `timeout`,
`mismatch`, `busy` (command queue full). Published when the command finishes (see hvac-driver.md).
`remote_temp` gets no result when accepted; only an out-of-range number is
answered (`range`, with an id from the same sequence). Unparsable or wrongly
typed `remote_temp` payloads get none: they are counted and noted on
`debug/log`.

### `B/env/state`
See "Environment data contract" below (authoritative).

### `B/sys/state`
`{"fw":"1.0.0","ip":"192.168.1.20","rssi":-58,"uptime_s":86400,
"heap_free":182000,"reset":"power_on"}` every 60 s and on IP change.

### `B/sys/set`
`{"reboot":true}`, `{"debug":{"mqtt_log":true,"packets":true}}`. Debug toggles
are runtime-only (reset on reboot).

### Outdoor temperature (`env.out_topic`)
Optional input for `ventilate` (`sensors.md` "Humidity limits"). With
`env.out_src` `mqtt` the bridge subscribes to the configured topic, as a fourth
subscription next to the three under `B`.
- The payload is a JSON document (<= 512 bytes) read at `env.out_path`
  (default `.temperature`), or a bare number when the path is empty.
- The number is Fahrenheit when `unit.display_f` is set, else Celsius. Values
  outside -50..60 C are rejected.
- Retained messages are ignored: only a live publish counts as fresh.
- The topic has no `+`, `#`, `$` or control character, no empty level, at most
  64 characters, and is neither `B` nor below it (a loop through our own
  publishes). A rejected topic leaves the subscription off and shows up as a
  "bridge config" warning in the device log.
- Setting or changing the topic while connected asks for a reconnect so the
  broker is told again. Clearing it does not: messages on the old topic are
  ignored until the next reconnect ends that subscription.
- A rejected payload is counted and noted on `B/debug/log`; nothing is
  answered on `B/hvac/result`.

## Planned restart and link state
- `SYS_REBOOTING` (REST, OTA, MQTT `sys/set`, button, factory reset): the bridge
  publishes retained `offline` on `B/availability` (QoS 1) at once and nothing
  else afterwards, not even after a reconnect; commands are ignored. The
  restart is scheduled at least 500 ms later so the client can flush.
  From the announcement on, the esp-mqtt tags `transport_base` and
  `mqtt_client` are muted (the restart's Wi-Fi stop kills the socket and they
  would log it as `E`), and the Wi-Fi driver logs its stopped-state failures
  as `W`; a cancelled restart restores both. Real errors keep their level.
  `SYS_FACTORY_RESET_FAILED` (no restart follows) puts the bridge back to
  normal: `online`, subscriptions, discovery and state are published again.
- The connection state is polled (1 s) from an atomic the esp-mqtt task sets,
  so a dropped link event cannot leave the bridge on a stale state. Callbacks
  that cannot log (bus handlers, Wi-Fi events) count their drops; the owning
  task logs the counts.

## Home Assistant discovery
Enabled by `mqtt.discovery` (default true), prefix `mqtt.discovery_prefix`.
Published (retained) after `online` on every MQTT connect, one message per
entity, each <= 3 KB, sent one per event-loop turn so nothing blocks. Turning
discovery off publishes empty retained payloads to remove them. The catalog has
23 entities: a pass sends at most 23 messages, an entity the build cannot
provide gets an empty (removal) payload.
`unique_id` = `<node>_<entity>` where `<node>` = last 6 hex of MAC; all
entities share one `device` block (identifiers, name = hostname,
manufacturer `e4m-hvac`, model `Atom S3 Lite`, `sw_version`) and
availability from `B/availability`. Where more than one source applies the
entity uses a list (HA abbreviations `avty`, `t`, `val_tpl`, `avty_mode`) with
`availability_mode: all`:

| Entities | Available while |
|---|---|
| Climate, room temperature, compressor, operating | `B/availability` is `online` AND the unit link is up: the second entry reads `B/hvac/state` with `val_tpl` mapping `link` true to `online`, false (or missing) to `offline` |
| Env sensors | `B/availability` AND `B/env/availability` |
| Wi-Fi signal, uptime, IP, firmware, reboot | `B/availability` only (a single `availability_topic`) |

So with no heat pump connected the climate shows `unavailable` instead of an
`idle` action.

| Entity | Component | Key details |
|---|---|---|
| Climate | `climate` | `modes` = `off,auto,cool,dry,fan_only` (+`heat` if supported); mode state template folds power into `off`; command templates emit JSON to `B/hvac/set`; `temperature_*` with `min_temp`, `max_temp`, `temp_step`, `precision`; `current_temperature` from `room_temp`; `fan_modes`; `swing_modes` (vane) and `swing_horizontal_modes` (wide vane); `action_template` from `operating` + mode |
| Room temperature | `sensor` | from `hvac/state`, `device_class: temperature` |
| Compressor | `sensor` | `compressor_hz`, diagnostic |
| Operating | `binary_sensor` | `operating`, `device_class: running` |
| Env: temperature, humidity, pressure, gas, IAQ, CO2eq, bVOC | `sensor` | only for fields the active sensor build provides |
| Env: Ventilate (`env_ventilate`), Humidify (`env_humidify`) | `binary_sensor` | demand flags from `env/state`, every sensor build, no device class; the template yields `ON`, `OFF` or `None` (unknown, while the field is omitted) |
| Wi-Fi signal, uptime, IP, firmware | `sensor` | from `sys/state`, diagnostic, disabled by default except RSSI |
| Reboot | `button` | publishes to `B/sys/set`, `entity_category: config` |
Entity names are English constants (not translated).

## Tests (native, fake transport)
Topic building incl. placeholder expansion and invalid base topics; every
token both ways; set-patch parsing (valid, partial, invalid value rejects
all, oversize, malformed JSON, wrong types, NaN/inf); remote temp boundaries
and its `range` result; state payload golden
JSON; coalescing/throttle with fake clock; discovery payloads parse as JSON,
fit 3 KB, contain unique ids, and removal payloads are empty; availability
lists per entity class; availability ordering (online published before
discovery); no secret ever appears in any published payload.

## Environment data contract (for controllers)
Goal 2 consumers (fresh-air exchanger, purifier and humidifier controllers on
other ESP32 boards, Home Assistant automations) rely on `B/env/state`.
Treat it as a public, versioned API.

```json
{"schema":1,"seq":1042,"ts":1796050000,"uptime_s":3600,
 "temperature":22.4,"humidity":41.2,"pressure":1008.3,"pressure_sl":1013.1,
 "dew_point":8.6,"abs_humidity":8.1,
 "gas_kohm":152.3,"iaq":48,"static_iaq":52,"iaq_accuracy":3,
 "co2eq":520,"bvoc":0.6,"gas_pct":71,
 "ventilate":false,"humidify":false,
 "valid":{"climate":true,"iaq":true}}
```
(`valid.iaq` exists on BSEC2 builds only, see below.)
| Field | Unit | Notes |
|---|---|---|
| `schema` | int | 1. Additive changes keep it; a breaking change increments it and is stated in the release notes |
| `seq` | u32 | +1 per publish, resets on boot (lets consumers spot loss/restart) |
| `ts` | s | UTC epoch of the measurement; **omitted** until SNTP has synced |
| `uptime_s` | s | device uptime at the measurement |
| `temperature` | C | after `env.temp_offset_c` |
| `humidity` | % RH | |
| `pressure`, `pressure_sl` | hPa | `pressure_sl` only if `env.altitude_m` is set |
| `dew_point` | C | Magnus, derived from temperature + humidity |
| `abs_humidity` | g/m3 | derived; compares indoor vs outdoor air for ventilation decisions |
| `gas_kohm` | kOhm | raw gas resistance (BME688 builds) |
| `iaq`, `static_iaq` | index 0-500 | BSEC2 builds only |
| `iaq_accuracy` | 0-3 | 0 stabilising, 1 low, 2 medium, 3 high |
| `co2eq`, `bvoc` | ppm | BSEC2 estimates, not true CO2/VOC |
| `gas_pct` | % | BSEC2 gas percentage |
| `ventilate` | bool | indoor air asks for ventilation (IAQ or humidity high), with hysteresis and dwell; **omitted** when unknown |
| `humidify` | bool | indoor air asks for humidification, same rules; **omitted** when unknown |
| `valid.climate` | bool | T/RH/pressure plausible and sensor responding |
| `valid.iaq` | bool | `iaq_accuracy >= 2`; **omitted** on builds without IAQ (ENV IV, BME688 without BSEC2), where `valid` holds `climate` only |

Rules:
- Fields the build or sensor cannot provide are **omitted** (never null, NaN or
  a 0 placeholder). Estimated values are only published once valid.
- Cadence: every `env.interval_s` (default 30 s, min 10 s) and immediately
  on a significant change (deadband: T 0.2 C, RH 1 %, pressure 50 Pa, IAQ 10,
  gas 10 %; any change of `ventilate` or `humidify`), with a minimum gap of 5 s
  between publishes. QoS 0, retained.
- `ventilate` / `humidify` see the INDOOR air only (`sensors.md` "Demand
  flags"): compare with outdoor air before acting. A missing flag is
  "unknown", never `false`.
- Sensor loss: publish once `{"schema":1,"seq":n,"valid":{"climate":false,
  "iaq":false}}` (`"iaq"` only on IAQ builds) and set `B/env/availability` to
  `offline`.
- Consumers must require `B/availability == online` AND
  `B/env/availability == online` AND data age <= 3 x `env.interval_s`
  (measured with their own receive time; `ts` is informational). Anything else
  is "unknown": fall back to a safe default, never to the last value forever.
- Not our job (documented guidance for consumers): minimum actuator on/off
  times, rate-limiting actuator commands, weighing outdoor conditions. Those
  who use raw values instead of the flags also own hysteresis and thresholds,
  and ignore IAQ while `valid.iaq` is false.

Bosch IAQ reference scale: 0-50 good, 51-100 average, 101-150 slightly
polluted, 151-200 polluted, 201-250 heavily polluted, 251-350 severely
polluted, >350 extremely polluted.

HA discovery for env values: temperature (`temperature`), humidity
(`humidity`), pressure (`pressure`), dew point (`temperature`), absolute
humidity (no device class, `g/m3`), IAQ (`aqi`), static IAQ, gas resistance,
gas percentage, CO2eq and bVOC (no device class: estimates), each with
`state_class: measurement`, availability from both availability topics. No
entity reads `valid.*`, so the missing `valid.iaq` is harmless to Home
Assistant.
