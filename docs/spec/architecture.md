# Target design: architecture

Layers, components, tasks, events, resource budgets, repository layout.

## Principles
1. **Functional core, thin shell.** Logic lives in `core/` (no ESP-IDF, no
   FreeRTOS, no `<Arduino.h>`) and runs on the host under Unity. Glue wraps it.
2. **Ports, not globals.** Cores see the world through small abstract
   interfaces (`IClock`, `IUart`, `IStore`, `II2c`, `ICrypto`, `IRandom`,
   `ITransport`, ...). Glue implements them with IDF. Tests implement fakes.
   `IClock` is shared (`app_events`); every other port lives in the component
   that consumes it (`include/e4m/<name>/ports.hpp`).
3. **Components talk only through events** (`app_events`) and read-only
   snapshots. No component includes another component's glue.
4. **Actors for stateful things.** A stateful component owns its state in one
   task (or one event-handler context). Others send it commands, never touch
   its state.
5. **No blocking in handlers.** Event handlers return in < 1 ms. Anything
   slower is posted to the owning actor.
6. **Bounded memory.** Fixed-capacity buffers in hot paths (UART decode, event
   payloads). Heap allocation only on request/publish paths with bounded size.
7. **One owner per concern** (settings, state snapshot, log ring, LED).

## Repository layout
```
platformio.ini            envs: atoms3, atoms3-nobsec, atoms3-env4, native
partitions.csv            nvs, otadata, ota_0 3M, ota_1 3M (docs/flash-layout.md)
sdkconfig.defaults        IDF options (rollback on, size opt, log level, ...)
main/                     app_main: build objects, inject ports, start
e4x-modules/              git submodule: shared components, web core, tools, tests
components/<name>/
    core/                 PURE C++ (namespace e4m::<name>), host-testable
    include/e4m/<name>/   public headers
    src/                  IDF glue (CMake component sources)
    CMakeLists.txt
test/<name>/test_*.cpp    Unity suites (native env)
test/fakes/               shared fakes (clock, uart, store, i2c, crypto)
web/                      product part of the SPA + i18n tables (see i18n-ui.md)
tools/                    check.sh, mock_server.py, device_smoke.py, vendor fetch
docs/                     documentation (this folder)
```
Cores must build for both targets from the same files. Phase 3 proves and
documents the mechanism in `docs/spec/testing.md`.

## Components
Own ones: `board`, `product`, `product_api`, `cn105`, `hvac`, `sensors`,
`outdoor`, `mqtt_bridge`. The others come from `e4x-modules`.

| Component | `core/` (pure) | Glue |
|---|---|---|
| `board` | pin map, capability constants | - |
| `app_events` | event ids + POD payloads | `esp_event` loop wrapper |
| `cn105` | frame builder, stream decoder, checksum, value maps | - |
| `hvac` | connect/poll/command state machine, validation | UART actor, `esp_timer` |
| `units` | C/F conversion, clamping, local time (UTC offset, DST rules) | - |
| `settings` | schema, defaults, validation, (de)serialise | NVS `IStore` |
| `auth` | password hash/verify, session table, CSRF rule, lockout | mbedtls `ICrypto`, `esp_random` |
| `product` | names, events, tokens and settings groups of this firmware | - |
| `product_api` | REST routes, state and SSE events of heat pump and sensors | bus subscriptions |
| `api` | routes: request -> response as pure functions | `esp_http_server`, SSE, static assets |
| `mqtt_link` | connection life cycle, discovery engine, `sys/*` topics, CA store | `esp-mqtt`, TLS, bridge task |
| `mqtt_bridge` | heat pump and sensor topics, payloads, commands, entities | bus subscriptions |
| `net` | STA/AP state machine, backoff, setup window | Wi-Fi, DNS captive, mDNS, scan |
| `sensors` | `IEnvSensor`, compensation math, sample scheduling, demand flags | I2C driver, BME688/BSEC2 |
| `outdoor` | outdoor temperature parser, poll back-off | REST poller task (`esp_http_client`, TLS) |
| `logbus` | ring buffer, redaction, level filter | `esp_log` hook, SSE sink |
| `ui_button` | debounce + long-press detector | GPIO ISR, `esp_timer` |
| `status_led` | state -> colour/pattern | `led_strip` (RMT) |
| `ota` | image header/size checks, rollback policy | `esp_ota_ops`, upload stream |
| `system` | reboot/factory-reset coordination, uptime | `esp_system`, NVS erase |

Dependency rule: `X/core` may depend on `app_events` headers and `units`;
glue may depend on its own `core` plus `settings`/`app_events`. No cycles.

## Runtime model
- Dedicated **app event loop** (own task, prio 5, 4.5 KB) separate from the
  system loop used by Wi-Fi/IP. Handlers must not block.
- Tasks (priorities relative; final numbers live in `e4m/rtos.hpp` of `e4x-modules` and in `components/board/include/e4m/product_rtos.hpp`):
  | Task | Why | Notes |
  |---|---|---|
  | `hvac` | UART event queue + command queue + timer ticks | actor, highest app prio, pinned to core 1 |
  | `sensors` | I2C sampling, BSEC2 call schedule | sleeps until next due time |
  | `outdoor` | REST poll of the outdoor temperature | exists only while `env.out_src` is `rest` (created at boot or by a config change, ends itself when switched off); 8 KB stack for TLS, lowest app prio |
  | `app_evt` | app event loop | |
  | `httpd`, `mqtt`, Wi-Fi/lwIP | IDF-owned | tune stack sizes only |
  | LED / button | `esp_timer` callbacks, no dedicated task unless RMT needs one | |
- Time: monotonic 64-bit `esp_timer_get_time()` behind `IClock`. No 32-bit
  `millis()` comparisons (wraparound class of bugs).
- Everything periodic uses `esp_timer`, not loops.

## Lock order and boot safety
- **Lock order: api -> settings -> system -> logbus.** A task holding one of
  them may only take locks further right. REST handlers hold the api mutex,
  then the settings lock, then call `system::request_*` (coordinator lock).
  The coordinator lock guards its own state only: the erase (which takes the
  settings lock) and the restart run with it released (`SysCoordinator::
  run_due`, tested with a lock-rank checker in `test_system/test_lock_order`).
- **Boot-loop breaker** (`system/boot_guard`): a counter in RTC_NOINIT memory
  (magic + build id + count + check word) counts every boot as unproven until
  `BootDone` plus 30 s without a reset. Three unproven boots in a row start
  **safe mode**: logbus, bus, settings (defaults, changes in RAM only, NVS
  never written; only the admin record is read, so the setup stays closed),
  net, api, ota, system, ui_button, status_led; NOT hvac, sensors,
  mqtt_bridge. Nothing halts in safe mode. It ends with a power cycle (RTC
  memory is lost), a new image (OTA changes the build id) or a planned
  restart (factory reset, reboot request). Optional components (sensors,
  mqtt_bridge, status_led, ui_button) never halt a normal boot either.
- **Factory reset** erases up to 3 times (200 ms apart), then once deep
  (`nvs_flash_deinit`, `nvs_flash_erase`, `nvs_flash_init`); only a success
  reboots. If all fail the device keeps running, posts
  `SYS_FACTORY_RESET_FAILED` (LED: latched Error) and accepts a new request.
- Constants: bus queue 16, subscriber slots 32 (>= 4 free, `check.sh` guard
  counting `bus::subscribe(` sites), critical post wait 100 ms, safe mode
  after 3 failed boots, stable window 30 s, reboot minimum delay 500 ms.

## State sharing
- Owner publishes typed events on change.
- `Snapshot` (mutex-protected plain struct copy) holds the latest HVAC
  settings/status, env reading, net info, sys info. REST `GET /api/state` and
  new SSE/MQTT subscribers read it. Writers: the owners only.

## Logging
`esp_log` is hooked into `logbus`. Rules: never log secrets (passwords, PSK,
tokens, hash material); redaction filter is a second line of defence, not the
first. Levels default INFO; DEBUG selectable at runtime. Log text is English
only and not translated.

## Budgets (checked by `tools/check.sh`)
| Metric | Budget |
|---|---|
| App image (every env) | leaves >= 10 % of the smallest OTA slot free (`partitions.csv`, `e4x-modules/tools/size_report.py`) |
| Free internal heap 60 s after boot, Wi-Fi + MQTT + 1 SSE client | >= 150 KB (AP-only, no clients, measured: 166 KB, `toolchain.md`) |
| Largest free block | >= 60 KB |
| Min-ever free heap under load (MQTT + 3 SSE clients + REST every 2 s), measured on the board | >= 125 KB (measured 129.6 KB; idle 154 KB; largest block 98-114 KB) |
| Bus subscriber slots free at boot | >= 4 of 32 (worst case = pending-verify image) |
| Event handler latency | < 1 ms (assert in debug builds) |

The heap rows were measured before the outdoor REST source existed. Without
it the board shows 150.3 KB free 75 s after boot (STA, MQTT, one SSE client);
the outdoor task and its 8 KB stack exist only while the REST source is
selected. First HTTPS poll, measured on a test unit (public open-data server, no SSE
client): free heap 150.2 KB before, a dip to 112.3 KB during the handshake
(largest block 86 KB), then a steady 139.5 KB with the source selected, 10.7 KB
less than without it. The task's stack never used 4552 of 8192 B. One server
and certificate chain only; other chains may need more.

## Coding rules
- Namespace `e4m::<component>`; files `snake_case.{hpp,cpp}`; no `using namespace` in headers.
- `-Wall -Wextra -Werror` on our code; clang-tidy clean where practical.
- Prefer `std::array`, `std::string_view`, `std::optional`, `enum class`;
  avoid `std::string` in hot paths; no `new`/`delete` in cores except behind
  an explicit allocator-free container.
- Comments: at most 3 lines per block, 80 columns, only for non-obvious
  relations. Do not narrate the obvious.
- Public headers documented by types and names first; comment only intent.

## Platform and product
Other firmwares (fresh-air unit, garage door) are built on the same generic
parts. These live in the repository `e4x-modules`, here a git submodule.

| Layer | Where | Rule |
|---|---|---|
| Platform (generic) | `e4x-modules/components`: `app_events`, `settings`, `auth`, `api`, `mqtt_link`, `net`, `logbus`, `ota`, `system`, `ui_button`, `status_led`, `units`, `e4m_json`; web core and tools | No HVAC or sensor knowledge. |
| Product (this firmware) | `components/`: `board`, `product`, `product_api`, `mqtt_bridge`, `cn105`, `hvac`, `sensors`, `outdoor`; `web/` | May depend on platform; never the reverse. |

Seams (`e4x-modules/docs/product-contract.md`):
- **Names and pins**: `e4m/product.hpp`, read by the platform at compile time.
- **Events**: `product_events.hpp` numbers its own bases and settings groups.
- **Settings groups**: `product_settings.hpp` lists `unit` and `env`.
- **API**: `product_api` implements `api::IProductApi` (routes, state members,
  SSE events).
- **MQTT**: `mqtt_bridge` derives from `BridgeCore` (topics, commands,
  entities) and `BridgeTask` (bus subscriptions).
- **Web UI**: `web/src/product.js` fills in views, forms and menu entries.
