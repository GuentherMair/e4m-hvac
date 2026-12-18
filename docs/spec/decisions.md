# Target design: decisions

Binding decisions for the rewrite. Implementers: do not reopen them; if one
blocks you, report it instead of working around it.

## Product
Firmware for the **M5Stack Atom S3 Lite** (ESP32-S3, 8 MB flash, no PSRAM)
that bridges a Mitsubishi heat pump (CN105 port) to MQTT / Home Assistant and a
built-in web UI. LAN-only product.

## Goals
1. **HVAC bridge**: control and monitor a Mitsubishi heat pump via CN105,
   MQTT/Home Assistant and a built-in web UI.
2. **Environment data producer**: the BME688 measurements (humidity, air
   quality, temperature, pressure) are the input for LATER control of fresh-air
   exchangers (e.g. Zehnder ComfoSpot 50), air purifiers (e.g. Levoit
   200S/300S) and humidifiers (e.g. Levoit 450S) over MQTT. Those devices will
   be extended by custom ESP32 boards and/or firmware, which are separate
   projects. **In scope here:** a stable, versioned, well-documented MQTT data
   contract for such consumers (`mqtt.md` "Environment data contract") and a
   code base whose generic parts can be reused by those future firmwares.
   **Out of scope here:** the actuator control logic and the actuator
   firmwares.

## Decisions
| Topic | Decision |
|---|---|
| Framework | ESP-IDF (PlatformIO `framework = espidf`). No Arduino. C++17, no exceptions, no RTTI. |
| Style | Event-driven. Tasks only where blocking I/O exists. No polling loops, no `delay()` in app code. |
| Protocol | Own CN105 codec per `docs/hvac-protocol.md`. No third-party HVAC library. |
| MQTT | Redesigned (see `mqtt.md`). Home Assistant discovery included. Legacy topics are NOT preserved. |
| Web UI | Static gzip single-page app + JSON REST API + SSE live stream. Icon-first, minimal text. |
| i18n | English is the base. One optional compile-time override language replaces it (never both in the image). |
| Security | Hardened LAN baseline (see `security.md`). MQTT optionally over TLS, HTTP without. |
| Sensors | Exactly one env sensor per build. Default BME688 (+BSEC2 IAQ). Opt-in ENV IV (SHT40 + BMP280). BSEC2 excludable. |
| Settings | NVS only. No filesystem. Assets embedded in the app image. |
| OTA | Upload via UI/API, A/B slots, automatic rollback. |
| Reuse | Generic "platform" components are separable from "product" components (HVAC, sensors) and live in their own repository `e4x-modules`, a git submodule of every firmware (`architecture.md` "Platform and product"). |
| Time | SNTP wall clock (UTC epoch) used only to timestamp published data; the device works without it. |
| Extras in v1 | mDNS, remote room temperature, live log console, Wi-Fi scan in setup. |
| Setpoint step | 1 C default; 0.5 C selectable (`unit.step`), effective once the unit reports the extended encoding. |
| Out of scope | Timers (decode only), iSee control (read-only), function codes, HTTPS for the web UI, multi-board. |

## Hardware (Atom S3 Lite) - pins to be confirmed on the device in phase 3
| Role | GPIO | Source |
|---|---|---|
| HVAC UART RX | 2 | legacy config |
| HVAC UART TX | 1 | legacy config |
| I2C SDA | 38 | legacy config |
| I2C SCL | 39 | legacy config |
| WS2812 LED | 35 | legacy config + M5 library |
| Front button | 41 | M5 library |

All pins live in ONE header (`components/board/include/e4m/board.hpp`).

## Units and numbers
- Temperatures are Celsius everywhere on the wire, in events, in NVS.
- Fahrenheit is a display preference applied only in the UI. Conversion uses
  round-half-away-from-zero, and the F -> C -> F round trip must be stable for
  every whole degree in the allowed range (regression for a legacy bug).
- Allowed setpoint range: 16-31 C, whole degrees by default (0.5 when
  `unit.step = 0.5` and the unit supports it); user-configurable limits narrow
  the range.

## Non-goals
- Compatibility with old MQTT topics, old settings JSON files or old UI URLs.
- Support for ESP8266 or other boards.
- Any code or text copied from the legacy firmware.

## Future options (not in v1)
- **Button-confirmed claim.** Refuse `POST /api/setup` unless the button was
  pressed within the last N seconds, or require a press within N seconds after
  the POST while the SPA polls. Defeats a drive-by attacker whatever the window
  length, since they cannot press the button. Needs a new arm/confirm state in
  `net`, a polling step in the setup view, i18n keys and tests.
- **Trusted-browser device cookies** (OWASP "device cookie" pattern). A browser
  that logged in before gets a signed cookie and is counted apart from unknown
  clients, so guessing elsewhere cannot lock it out. Only worth it if untrusted
  devices can reach the board.

## Licence
LGPL-2.1-or-later headers with upstream attribution (see `docs/overview.md`).
Bosch BSEC2 binaries are fetched at build time under Bosch terms and are never
committed.
