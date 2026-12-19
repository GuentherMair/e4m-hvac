# Toolchain and build mechanics

Everything here is reproducible from a clean checkout with PlatformIO Core
installed and network access. Verified with PlatformIO Core 6.1.19.

## Pins
| Item | Pinned | Why |
|---|---|---|
| Platform | `platformio/espressif32@6.13.0` (exact, `platformio.ini`) | bundles ESP-IDF 5.5.3 (`framework-espidf` 3.50503.0) and GCC 14.2.0 (`toolchain-xtensa-esp-elf` 14.2.0+20251107) |
| Not chosen | 7.1.3 (IDF 6.1.0, GCC 15.2), 9.0.0 (published the day the work started) | IDF 6 is a major jump (removed/moved components); Bosch ships `libalgobsec.a` built with GCC 11.2 |
| Flasher | `tool-esptoolpy` 2.41100 (esptool 4.11.0) | comes with the platform |
| Host tests | `platformio/native@1.2.1`, Unity 2.6.1 (auto-installed) | host compiler is the system `g++`/clang |
| Board | `m5stack-atoms3` (8 MB flash, USB-Serial-JTAG hwid) | exists in the pinned platform; no PSRAM; the board JSON adds no Arduino macros to IDF builds |
| BSEC2 | `Bosch-BSEC2-Library` tag `1.10.2610` (algorithm 2.6.1.0) | fetched, never committed |
| BME68x SensorAPI | `BME68x_SensorAPI` tag `v4.4.8` | fetched, never committed |

PlatformIO lives in `~/.platformio/penv/bin` (`export PATH=$HOME/.platformio/penv/bin:$PATH`).
Installing the pinned platform moved an older global `espressif32` to
`espressif32@<its version>`; projects pinning that version still work.

## Env matrix
| Env | Macros (via CMake) | Fetched | Use |
|---|---|---|---|
| `atoms3` (default) | `E4M_SENSOR_BME688`, `E4M_BSEC2` | bme68x, bsec2 | product, BME688 + IAQ |
| `atoms3-nobsec` | `E4M_SENSOR_BME688` | bme68x | product, raw BME688 |
| `atoms3-env4` | `E4M_SENSOR_ENV4` | - | product, SHT40 + BMP280 |
| `atoms3-env4-marker` | `E4M_SENSOR_ENV4`, `E4M_VERSION_SUFFIX=-e2e` | - | OTA e2e only: same firmware, version `1.2.0-e2e`, tells the slots apart |
| `atoms3-env4-crashtest` | `E4M_SENSOR_ENV4`, `E4M_VERSION_SUFFIX=-crash`, `E4M_TEST_CRASH_AFTER_BOOT_MS=20000` | - | OTA e2e only: `abort()` 20 s after boot while still pending verify, the bootloader must roll back |
| `atoms3-env4-selftest` | `E4M_SENSOR_ENV4`, `E4M_SELFTEST` | - | bring-up only: `main/selftest.cpp` checks settings persistence, `esp_restart` and the factory reset over three boots, no network needed |
| `native` | - | - | host unit tests (Unity) |
| `hwcheck` | `E4M_SENSOR_BME688`, `E4M_HWCHECK` | bme68x | bring-up diagnostic, not product (`tools/hwcheck/`) |

Each env sets `board_build.cmake_extra_args = -DE4M_SENSOR=bme688|env4 [-DE4M_BSEC2=ON]`.
Root `CMakeLists.txt` -> `cmake/options.cmake: e4m_build_options()` turns them into
`-DE4M_*` for every component and runs the fetch scripts. `build_flags` do NOT
reach IDF components under PlatformIO; do not use them for macros.

## Shared modules
`e4x-modules/` is a git submodule with the components, web core, tools, fakes
and tests that all firmwares share. The commit it points to is part of this
repository's history, so a checkout always builds with the version it was
tested with.

| Task | Command |
|---|---|
| After clone or pull | `git submodule update --init` |
| Take a newer version | `git -C e4x-modules fetch && git -C e4x-modules checkout <tag or commit>`, `tools/check.sh`, then commit `e4x-modules` here |
| Change a shared module | work on a branch inside `e4x-modules/`, test with `tools/check.sh` there and here, push it there first, then commit the new pointer here |

CMake finds the components through `EXTRA_COMPONENT_DIRS` (root
`CMakeLists.txt`), PlatformIO's host tests through `lib_extra_dirs`. What a
firmware has to provide is in `e4x-modules/docs/product-contract.md`.

## Commands
| Task | Command |
|---|---|
| Get the shared modules | `git submodule update --init` (see "Shared modules") |
| Everything | `tools/check.sh` (layers, web blob, host tests, web tests incl. `node --test`, 3 firmware envs, sizes) |
| Host tests | `pio test -e native` (always `-e native`; bare `pio test` would target device envs) |
| One suite | `pio test -e native -f test_units` |
| Firmware | `pio run -e atoms3` (or `atoms3-nobsec`, `atoms3-env4`) |
| Flash | `pio run -e atoms3 -t upload --upload-port <port>` |
| Fetch vendor code by hand | `python3 tools/fetch_bsec2.py`, `python3 tools/fetch_bme68x.py` |
| Image size vs OTA slot | `python3 e4x-modules/tools/size_report.py [--partitions CSV] env...` (slot size read from `partitions.csv`, see `docs/flash-layout.md`) |
| Bounded serial read | `python e4x-modules/tools/serial_capture.py <port> <seconds> [--reset] [--until REGEX]` (penv python) |

Never open an unbounded monitor in agent runs: macOS has no `timeout`.
`serial_capture.py --reset` pulses EN through RTS, so the first boot line is
captured; IO0 stays high so the chip never enters download mode.

## Linux hosts
`check.sh` has nothing macOS-only. Differences to expect on Linux:
- Host tests build with GCC, not Apple clang: warnings that are `-Werror` there
  can pass on macOS.
- ASan on Linux also reports leaks (LeakSanitizer).
- Node 20 finds `test/web/*.test.js` itself; Node 22 goes through
  `test/web/index.js`. Same suites.

## Web UI pipeline
`e4x-modules/web/` + `web/` -> `e4x-modules/tools/build_web.py` -> one packed blob linked into the `api` component.
```
python3 e4x-modules/tools/build_web.py --lang en --out build/web \
        --pack build/web/web.bin --pack-cpp build/web/web_blob.cpp
```
- `--pack` writes the blob in the format of `e4x-modules/components/api/include/e4m/api/asset_pack.hpp`
  (index page is `/index.html`, every entry gzip -9, deterministic bytes);
  `--pack-cpp` wraps it as `e4m::api::kWebBlob`, `kWebBlobSize` and `kWebLang`
  (the language the UI strings were built with; `GET /api/hello` reports it).
  Files are rewritten only when their bytes change, so a no-op build does not recompile.
- Language: `custom_ui_lang` in `platformio.ini` (default `en`; `web/i18n/<code>.json`).
- PlatformIO compiles component sources itself and never runs CMake custom commands, so
  `extra_scripts = pre:e4x-modules/tools/pio_web.py` builds the blob before every `pio run`
  (language from `env.GetProjectOption("custom_ui_lang")`). `e4x-modules/cmake/e4m.cmake: e4m_embed_web()`
  declares the same output for `idf.py` (custom command with `web/`, the tool and
  `platformio.ini` as dependencies). Both write `build/web/` (gitignored); nothing generated is committed.
- The glue serves the stored gzip bytes with `Content-Encoding: gzip`, `ETag` (FNV-1a of
  the stored bytes, 304 on `If-None-Match`) and `Cache-Control: no-cache`.
  Every browser accepts gzip; `Accept-Encoding` is not inspected.
- Tests: `python3 -m unittest discover test/web` (writer, independent reader of the format,
  determinism), `node --test test/web`, and `tools/check.sh` hands the real blob to the
  host suite `test_api_glue_http` through `E4M_WEB_BLOB` (C++ reader against the Python writer).
- Size: about 19 KB gzipped for `en` (budget 40 KB).

## Integration (`main/main.cpp`)
Start order (each step logs `started <x>, free heap N B`; a failed mandatory step
restarts the chip after 5 s so a pending image rolls back, an optional one only logs):
`logbus` (hooks `esp_log`) -> event bus -> default event loop (httpd posts to it) ->
`system::begin_boot()` (boot counter, normal or safe mode) -> `system` -> `ui_button`
(optional, early so a long press works whatever fails later) -> `settings` (NVS + load;
safe mode: defaults in RAM) -> `ota` (arms the confirm window itself) -> `status_led`
(optional) -> `hvac` -> `sensors` (optional) -> `api` (then `ota::set_http_serving(true)`) ->
`mqtt_bridge` (optional) -> `net` LAST -> bus headroom check -> `SYS_BOOT_DONE` (retried
until accepted, also from the main loop) -> `system::boot_done()` (30 s stability timer).
Safe mode (3 failed boots in a row, see `architecture.md`) skips `hvac`, `sensors` and
`mqtt_bridge`, starts `settings` with `StartMode::VolatileDefaults` and never halts.
- **One settings lock.** `net::default_settings_guard()` now forwards to
  `settings::lock()/unlock()` (the settings mutex is not recursive; nothing may take it from a
  change sink). `net`, `mqtt_bridge` and `api` all receive that guard; `hvac`/`sensors`
  config callbacks use `settings::Guard` and copy values out.
- **One reboot coordinator.** The `system` glue owns it (mutex + `esp_timer`). The api glue's
  `ISystemControl` forwards to `system::request_reboot/request_factory_reset`
  (`api::system_control()` is what main hands to `OtaUpload`); `api::Deps` lost its
  `reboot/erase/restart` fields. MQTT `sys/set`, the button and REST all converge there.
- **Debug fan-out.** REST (`api::DebugHook`) updates the merged flags and calls
  `hvac::set_debug_packets`, `logbus::set_level`, `mqtt_bridge::set_debug_flags`; the MQTT hook
  calls `hvac::set_debug_packets` and `api::mirror_debug`. A logbus sink forwards lines to
  `mqtt_bridge::debug_log_line` while `debug.mqtt_log` is on. The REST hook runs inside the
  request, i.e. WITH the settings lock held.
- **Config follower.** The `app_main` task stays alive: the `SYS_CONFIG_CHANGED` handler only sets
  a bit and notifies it; the task then reads `unit.led_enabled`, `net.ssid`, `mqtt.host` under the
  lock and calls `status_led::set_enabled/set_expected`.
- **Health report** (every 60 s, first at 15 s, 64-bit uptime so it stays on schedule past
  49.7 days): heap (free, minimum, largest block), bus statistics (posted, dropped,
  subscribers used/capacity), stack never used per task, idle share per core (FreeRTOS run-time
  stats), last environment reading. Dropped events are also reported by the main task, at most
  once a second; the bus itself never logs on its post path.
- `limits.extended` (the unit's 0.5 C latch): `hvac::extended_temp()` is set from the new
  `IHvacSink::extended_temp()` right before the settings event that announces it; the api
  snapshot keeps it across limits reloads.
- Factory reset erases the NVS namespaces `e4m`, `e4m_bsec` and `nvs.net80211`. The Wi-Fi
  driver never persists credentials: `esp_wifi_set_storage(WIFI_STORAGE_RAM)` and
  `CONFIG_ESP_WIFI_NVS_ENABLED=n` (it also never reads leftovers of older firmware). NVS marks
  erased entries, it does not scrub flash.
- PBKDF2: `auth::kMaxIterations` is 100 000 (was 1 000 000); stored records above it are refused.
- OTA: `esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES)`, so the slot is erased sector by sector as
  data arrives instead of blocking httpd for seconds; the upload is strictly sequential.

## Heap and stack tuning (`sdkconfig.defaults`)
Applied after the first board measurements (below), NOT yet measured on the board:
| Option | Was | Now | Why |
|---|---|---|---|
| `ESP_WIFI_STATIC_RX_BUFFER_NUM` | 10 | 6 | 1.6 KB each, permanent; IDF wants it >= `ESP_WIFI_RX_BA_WIN` (6) |
| `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM`, `..._TX_BUFFER_NUM` | 32, 32 | 16, 16 | caps the peak only |
| `LWIP_MAX_SOCKETS` | 12 | 14 | httpd 7 + 3 internal, MQTT, DNS, spare |
| `ESP_MAIN_TASK_STACK_SIZE` | 4096 | 6144 | float `%f` in the health log |
| `ESP_SYSTEM_EVENT_TASK_STACK_SIZE` | 2304 | 3072 | 1520 B never used |
| `LWIP_TCPIP_TASK_STACK_SIZE` (tiT) | 3072 | 4096 | 1240 B never used |
| `ESP_TIMER_TASK_STACK_SIZE` | 3584 | 4096 | runs reboot, NVS erase, mark-valid |
App event queue 32 -> 64 (`e4m/rtos.hpp`), subscriber slots 24 -> 32 (now 40). Expected net
effect: about +6 KB for the RX buffers, -4.5 KB for the stacks; the 150 KB budget at 60 s with
MQTT and one SSE client still needs the measurement (the reviewers estimated 128 KB before).
Ideas if it stays short: AMPDU RX off, `RX_BA_WIN`/static RX 4, smaller lwIP windows.

## Hardware bring-up notes
- Serial: `python e4x-modules/tools/serial_capture.py /dev/cu.usbmodemXXXX 60 --reset` (reopens the port when the
  chip restarts and USB re-enumerates). Do NOT hold RTS (reset) for long: it can wedge the host-side CDC
  driver (no output, esptool "No serial data received"). `e4x-modules/tools/usb_reenumerate.c` (macOS, IOKit,
  selects the device by its USB serial number) recovered it without touching the board.
- macOS redacts SSIDs in `system_profiler SPAirPortDataType` (`<redacted>`, no Location permission), so
  the setup SSID is confirmed from the serial log (`net_wifi: AP 'HVAC-<last6>' on channel 1`).
- Self-test: `pio run -e atoms3-env4-selftest -t upload ...`, then capture 40 s with `--reset`;
  three boots end in `selftest: 3/3 ... PASS`. Flash a product env afterwards. The phase is kept in
  NVS namespace `e4m_test2`.

## Measured on the board (`atoms3-env4`, ESP32-S3 rev v0.2, AP-only, no clients; before the tuning above)
| Item | Value |
|---|---|
| Image | 1 116 096 B (35.5 % of the slot) |
| Free heap, boot done / 135 s | 166 336 B / 166 116 B (minimum ever 165 316 B), largest block 122 880 B |
| Heap per start step (B) | bus -6 K, hvac -12.4 K, sensors -5.8 K, api -24.7 K, mqtt_bridge -12.4 K, net -55.9 K |
| Event bus | posted 32 after 135 s, dropped 0, slowest handler 78 us |
| Idle share | core0 99 %, core1 99 % |
| Stack never used (B of size) | main 1448/4096, app_evt 2972/4096, hvac 1676/4096, sensors 1628/4096, net 2112/5120, net_dns 1320/3584, httpd 7052/8192, api_sse 5180/6144, mqtt_br 3752/8192, ui_btn 2292/3072, esp_timer 3064/3584, sys_evt 1520/2304, tiT 1240/3072, wifi 3892/6656 |
| HVAC attempts without a unit | at 0.2, 4.7, 12.2, 24.7, 57.2, 119.8 s: backoff 2/5/10/30/60 s plus 2.5 s per attempt, baud alternates, no warnings |
See "Event bus sizing" below for the bus numbers with STA, MQTT and an SSE client.
The 150 KB heap budget includes MQTT and one SSE client, which cannot be exercised without a
network: about 16 KB of margin remain before the STA netif, mDNS, SNTP, esp-mqtt and a client
socket take their share. Wi-Fi IRAM optimisation is off (`sdkconfig.defaults`), it gave +18 KB.
Stacks of tasks whose heavy paths (MQTT discovery, scans, requests) did not run are untested.

## Host/IDF dual build
The same files under `components/<name>/core/` and `include/e4m/<name>/`
build in both targets.

| Target | How |
|---|---|
| IDF | `components/<name>/CMakeLists.txt` calls `e4m_component([REQUIRES ..] [PRIV_REQUIRES ..])` (macro in `e4x-modules/cmake/e4m.cmake`): globs `core/*.cpp` + `src/*.cpp`, public `include/`, private `core/` + `src/`. C++ gets `-std=c++17 -Wall -Wextra -Werror` (vendored C is exempt). |
| native | `lib_extra_dirs = components, e4x-modules/components`; each `components/<name>/library.json` sets `srcDir=core`, `includeDir=include`, so `src/` (IDF glue) is invisible to the host. Flags come from the `native` env: `-std=c++17 -Wall -Wextra -Werror -I test/fakes -I e4x-modules/test/fakes`. |

Rules that follow:
- Pure public headers go in `include/e4m/<name>/`; headers that need IDF go in `src/`.
- Cross-component references use `REQUIRES` (IDF) and are found by `#include` (LDF, `chain+`) on the host.
- LDF scans only project and library sources, not headers under `-I test/fakes`:
  a test file must itself `#include` one header of every component it uses
  (see `e4x-modules/test/test_fakes/test_fake_clock.cpp`).
- Ports (`IClock`, later `IUart`, `IStore`, ...) live in `e4x-modules/components/app_events/include/e4m/ports.hpp`, namespace `e4m`.
- `board` and `units` are classified `platform` (everything may depend on them).
- Early-expansion gotcha: IDF evaluates component CMake once in script mode;
  no `CONFIGURE_DEPENDS` or targets there (handled inside `e4m_component`).

Test layout: PlatformIO 6.1 treats only directories named `test_*` as suites, so
suites are `test/test_<name>/test_<topic>.cpp` (see the correction in `testing.md`).
Each suite is its own binary with its own `main()`.

## Vendor code (fetched at build time, gitignored `vendor/`)
`tools/vendorlib.py` downloads the pinned GitHub tag archive (urllib, curl fallback),
writes only whitelisted members, and checks pinned SHA-256 digests. Idempotent;
CMake runs it at configure time, so a clean checkout builds with network only.

| Vendor | Source | Licence | Lands in |
|---|---|---|---|
| BSEC2 | github.com/boschsensortec/Bosch-BSEC2-Library, `1.10.2610` | Bosch proprietary (`vendor/bsec2/LICENSE.md`; use implies acceptance). Never commit the binary or headers. | `vendor/bsec2/esp32s3/libalgobsec.a`, `inc/*.h`, `config/` |
| BME68x SensorAPI | github.com/boschsensortec/BME68x_SensorAPI, `v4.4.8` | BSD-3-Clause | `vendor/bme68x/` |

Link: `components/sensors/CMakeLists.txt` adds `bme68x.c` (both BME688 envs) and
links `libalgobsec.a` (`E4M_BSEC2` only) with `-I vendor/*/`. `libalgobsec.a` links
unchanged under IDF 5.5.3 / GCC 14.2 for ESP32-S3; `bsec_get_version()` and
`bsec_init()` run at boot (`sensors::log_build_probe`). The image only grows
by what is referenced (`--gc-sections`), so size grows when real BSEC calls land.

## Known gotchas
- `sdkconfig.defaults` only seeds options missing from the generated
  `sdkconfig.<env>`; delete that file after editing defaults.
- Generated `sdkconfig.<env>`, `.pio/`, `managed_components/` are gitignored; `dependencies.lock` is committed (pins `espressif/mdns` 1.14.1, `espressif/led_strip` 3.0.3).
- PlatformIO re-runs CMake only when root `CMakeLists.txt`, `main/CMakeLists.txt` or `sdkconfig.defaults` changed: after editing a component `CMakeLists.txt` or `idf_component.yml`, run `touch CMakeLists.txt`.
- Image header flash mode is DIO by design; the second-stage bootloader switches to QIO (boot log: `qio_mode`).
- IDF passes `-std=gnu++2b` first; our later `-std=c++17` wins.
- Reset reason after flashing is `USB peripheral`; `esp_restart()` shows `software`.
- System `python3` may be 3.12+, where `unittest discover` exits 5 without tests: `project_check.sh` runs it only where `test_*.py` files exist.
- WS2812 on GPIO35 is GRB wire order; the M5 library caps brightness at 40/255.
- mDNS and `led_strip` are IDF managed components (declared in the `idf_component.yml` of `net` and `status_led` in `e4x-modules`, fetched into `managed_components/` at configure time; `REQUIRES mdns` works with the short name).
- PlatformIO builds components itself: CMake `add_custom_command` rules are not run (see "Web UI pipeline").
- After editing `sdkconfig.defaults`, delete `sdkconfig.<env>`; `touch CMakeLists.txt` after editing a component `CMakeLists.txt`.
- Image sizes (bytes, `check.sh` output): `atoms3` 1 180 992, `atoms3-nobsec` 1 136 064, `atoms3-env4` 1 133 200 before MQTT over TLS, which adds about 6 KB (36-38 % of a 3 MiB slot; the limit is 10 % of the slot free).

## Event bus sizing
The app event queue holds 16 events and the `app_evt` stack is 4608 B. Both
come from the board, with these rules:
- `kQueueAppEvents` = max(16, 2 x `queue_peak`), rounded up to a multiple of 8.
- `kStackAppEvents` = bytes used on the deepest path + 2048, rounded up to 256.
  The deepest path is the slow-handler warning (`kSlowHandlerUs`), which logs
  from `app_evt` through the logbus hook.

`e4x-modules/test/test_app_events` pins both constants to the measured values below:
re-measure before changing either.

Scenario (`atoms3-env4`, no HVAC unit attached, a bench unit): boot with STA, an
MQTT broker, one open SSE client and the sensor; after the `BOOT_DONE` burst
change one setting and restore it, send 10 `POST /api/hvac` commands, turn
debug packets on for 30 s; read the health log at 15, 75 and 135 s. Not
exercised: a heat pump on the line, an OTA upload.

| Item | Instrumented, before the tuning | Latest-value events, queue 16, stack 4608 |
|---|---|---|
| Event bus at 135 s | posted 63, dropped 0, coalesced 0 | posted 63, dropped 0, coalesced 0 |
| `queue_peak` | 1 | 1 |
| `payload_peak_bytes` | 65 | 49 |
| Free heap at 15 / 75 / 135 s (B) | 140 456 / 140 248 / 140 288 | 140 632 / 137 324 / 140 448 |
| Minimum free heap, largest block (B) | 128 712, 94 208 | 127 284, 94 208-98 304 |
| `app_evt` stack never used (B of size) | 2956 of 4096 | 3468 of 4608 |
| Slowest handler | 305 us | 71 us |

These runs had the outdoor task running idle (8.6 KB of heap). It is now
created only while the REST source is selected: free heap 75 s after boot is
150.3 KB without it.

Free heap moves by about 3 KB between samples and between runs of the same
image (140.1 KB and 137.0 KB at 75 s), and the minimum by up to 7 KB; the
bus changes are well below that. At this load the producers are slower than
`app_evt`, so a notification never waits long enough to absorb a second post
(`coalesced` stays 0) and the queue never holds more than one event.

Measurement builds (not released):
- Burst: 300 `NET_RSSI` posts back to back plus one last value, three rounds.
  Every round: 301 posts accepted, none dropped, the last value delivered,
  96-102 handler calls for 301 posts (537 coalesced in total), `queue_peak` 4.
- Stack: with `kSlowHandlerUs = 1` the warning path runs about once a second
  and `app_evt` has 1764 of 4096 B never used (2332 B used, against 1140 B
  without the warning), the figure behind 4608.

Effect on RAM: the queue shrinks by 48 slots of 16 B (768 B), the stack grows
by 512 B, and the slots and counters add 120 B of static RAM. The net gain
is about 0.1 KB; what the change buys is that the frequent value events no
longer allocate heap and a burst of them cannot fill the queue.

