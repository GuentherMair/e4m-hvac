# ESP4Mitsubishi legacy firmware: product, hardware and boot behaviour

Reference for the old Arduino firmware that runs on an M5Stack Atom S3 Lite and bridges a Mitsubishi heat pump to MQTT and a built-in web UI. It records what the old firmware does, which pins it uses, how it boots, and how its LED, language and compile-time switches behave, so it can be rebuilt on ESP-IDF without the old source.

Evidence labels used below: **legacy-config** = value taken from the old source only; **library-verified** = confirmed in a library installed next to the project (`M5AtomS3`, `M5Unified`, `M5Unit-ENV`, `FastLED`, `HeatPump`); **inferred** = deduced, not stated anywhere.

## Product summary

| Item | Fact |
|---|---|
| Name | "ESP for Mitsubishi" (E4M). Web footer reads `E4M build <date> @ <time> (prod/debug, up <uptime>)`. |
| Job | Read and control a Mitsubishi heat pump over its CN105 serial connector; expose it through MQTT and a web UI on port 80. Optionally publish room climate from an M5Stack ENV sensor unit. |
| Build system | Arduino sketch (`esp4mitsubishi.ino` plus numbered tab files `0_` to `8_`), Arduino-ESP32 core, one firmware image per language. |
| Defaults | Hostname `HVAC_<id>`; MQTT root topic `mitsubishi2mqtt`; setup access point IP `192.168.1.1/24`; HTTP `Server` header `ESP Async Web Server for Mitsubishi HVAC`. |
| Persistence | Four JSON files in SPIFFS: `/wifi.json`, `/mqtt.json`, `/unit.json`, `/others.json` (keys are listed in `settings-storage.md`). |
| Updates | Web upload of a `.bin` through the Arduino `Update` class (firmware image, or SPIFFS image when the file name contains `spiffs`). |

## Origin and licence

- Derived from the open-source project **mitsubishi2mqtt** (Copyright 2022 gysmo38, dzungpv, shampeon, endeavour, jascdk, chrdavis, alekslyse).
- Adapted for the M5Stack Atom S3 (Lite) as "ESP for Mitsubishi" (Copyright 2024 Günther Mair).
- The `COPYRIGHT` file grants the GNU Lesser General Public License, version 2.1 or (at your option) any later version, with the standard "no warranty" text. It says "This library", although the project is firmware.
- Both copyright lines must be carried into any derivative. Third-party library licences differ (GPLv3, LGPLv3, MIT, BSD, Bosch proprietary); they are listed in `build-and-config.md` and `environment-sensors.md`. This is a summary, not legal advice.

## Hardware: M5Stack Atom S3 Lite

| Item | Fact | Evidence |
|---|---|---|
| MCU | ESP32-S3, package QFN56 | library-verified (`M5Unified` package check) |
| Flash | 8 MB on-chip for the AtomS3 family; Lite assumed identical | `M5AtomS3` README (screen variant); Lite value inferred |
| RAM, PSRAM | Not stated in any local source | open question |
| Display | None on the Lite (the library README describes the variant with a 0.85 inch screen) | inferred |
| RGB LED | One WS2812-class LED, data on GPIO35 | library-verified (`LedDisplay.h`, `M5Unified`) and legacy-config |
| Button | One button on GPIO41, active low. The old firmware never reads it. | library-verified (`M5Unified`) |
| IR LED | Present on the Lite (GPIO4, inferred from the board-detection logic). Unused. | inferred |
| Grove port (HY2.0-4P) | "Port A": GPIO1 and GPIO2. The old firmware uses them as UART to the heat pump. | library-verified pin numbers, legacy-config use |
| Bottom header | The README says six GPIOs plus power pins are broken out but does not name them. | open question |
| USB | USB-C for power and flashing. To enter download mode: hold reset about 2 s until the internal green LED lights. | `M5AtomS3` README |

### Every GPIO used by the old firmware

| GPIO | Role | Old value defined in | Library-verified fact | Status |
|---|---|---|---|---|
| 1 | UART TX towards the heat pump (`HVAC_TX_PIN`) | `config.h` | Port A (Grove) pin; `M5Unified` calls it external I2C SCL | pin identity verified, role legacy-config |
| 2 | UART RX from the heat pump (`HVAC_RX_PIN`) | `config.h` | Port A (Grove) pin; `M5Unified` calls it external I2C SDA | pin identity verified, role legacy-config |
| 35 | WS2812 data (`LEDS_DATA_PIN`, 1 LED) | `esp4mitsubishi.ino` | `ATOMS3_LITE_LEDS_DATA_PIN` = 35 | verified |
| 38 | I2C SDA to the ENV unit (`I2C_SDA`) | `config.h` | `M5Unified` internal I2C bus of AtomS3/S3 Lite/S3U: SDA = 38; board-detection comment says GPIO38 is connected to nothing on the Lite | bus numbering verified; physical header position not in sources |
| 39 | I2C SCL to the ENV unit (`I2C_SCL`) | `config.h` | `M5Unified` internal I2C bus: SCL = 39 | same as GPIO38 |
| 41 | Button (not used) | none | `M5Unified` BtnA | verified, unused |
| 4 | IR LED (not used) | none | board-detection comment | inferred, unused |

### Serial and bus settings

| Interface | Setting | Evidence |
|---|---|---|
| HVAC UART | Object `Serial0` (UART0), 8 data bits, even parity, 1 stop bit (`SERIAL_8E1` set by the `HeatPump` library), RX=GPIO2, TX=GPIO1 | pins legacy-config, framing library-verified |
| HVAC baud rate | `HVAC_BITRATE` = **2048** in the Atom S3 branch (defect). CN105 runs at **2400** baud. A non-zero value disables the `HeatPump` library's own 2400-then-9600 fallback, so the first connect at boot fails; the next `hp.sync()` in `loop()` reconnects through the library path that uses 2400 (then 9600), which is probably why the firmware still works (inferred, not tested on hardware). Intended: 2400 8E1 from the start. | library-verified; recovery inferred |
| Debug console | `Serial` at 115200. On the Atom S3 this is meant to be the native USB-CDC port, separate from `Serial0`. This needs the Arduino IDE option "USB CDC On Boot: Enabled" (inferred; not recorded in the repository). | inferred |
| ENV I2C | `Wire`, SDA=38, SCL=39, 400 kHz, devices at 0x44 and 0x76 | legacy-config, addresses library-verified |

## Boot sequence in 10 steps

1. Open `Serial` at 115200 and log a banner (only in `DEBUG` builds).
2. Initialise the ENV unit: start I2C on GPIO38/39 at 400 kHz, probe SHT4x (0x44) and BMP280 (0x76), configure each found sensor.
3. Initialise the LED on GPIO35 and set it blue.
4. Build the default hostname `HVAC_` + hex id derived from the eFuse MAC.
5. Mount SPIFFS; if mounting fails, format it (it is not mounted again).
6. Load `wifi.json`, `mqtt.json`, `unit.json`, `others.json`. A missing, unreadable or oversize (>1024 bytes) file leaves defaults and, for the first two, sets `has_wifi_config`/`has_mqtt_config` to false. A `hostname` stored in `wifi.json` replaces the default.
7. Apply the hostname to the WiFi stack and build the signature string (build date and time, `prod`/`test`, `debug`, uptime).
8. Try WiFi: if an SSID is configured, join as a station for up to 12 s with a flashing red LED. If no SSID is configured or the join fails, start the setup access point with a captive portal and **end `setup()` there** (no MQTT, no heat pump).
9. Normal mode: register all web routes and start the server on port 80 (plus `/webserial` in `DEBUG` builds). If MQTT is configured, set the topics and connect (blocking, up to 6 `connect()` calls); on success subscribe to `<topic>/<fn>/set` and publish `online` (retained) on `<topic>/<fn>/availability`, which also carries the retained last-will `offline`.
10. Connect to the heat pump (`hp.connect`, blocking for at least about 2 s), publish the initial settings and status, then fall into `loop()`.

Each pass of `loop()` does, in order: sample the ENV unit and maybe publish (5 s / 30 s), refresh the signature (1 s), apply the WiFi watchdog, and then either serve DNS (setup mode, nothing else runs) or sync the heat pump (retry the connection every 60 s) and service MQTT (reconnect every 1 s, publish status at most every 30 s). `loop()` never sleeps or yields.

## LED colours actually implemented

The LED has no other meaning than the WiFi stages below. Colours are full brightness (FastLED default 255; no `setBrightness` call).

| LED | When | Where |
|---|---|---|
| Blue, steady | From `initLed()` at power-on. Stays blue if **no SSID is configured** (first boot, setup portal), because nothing changes it. | `3_led.ino`, `initWifi` |
| Red, 250 ms on / 250 ms off | While joining WiFi as a station, up to 12 s. Each cycle is a blocking 500 ms delay. | `flashLedWifiConnecting` |
| Red, steady | The WiFi join failed after 12 s; the device is now in the setup portal. | `connectWifi` |
| Off | WiFi connected and an IP address obtained. Stays off in normal operation. | `connectWifi` |

No LED change happens for MQTT, heat pump, firmware upgrade, WiFi loss after boot or errors. Blue therefore means both "booting" and "first-run setup portal". The board build without `M5STACK_ATOM_S3` has no LED and replaces the flash with a plain 500 ms delay.

## Compile-time configuration matrix

Switches live in `config.h` (first line of the sketch includes it). ESP8266 branches are ignored in this document.

| Macro | Shipped value | When defined | When undefined |
|---|---|---|---|
| `ESP32` | set by the core | ESP32 code paths (`WiFi.h`, SPIFFS file names with a leading `/`, `U_SPIFFS`, `ESP.restart()`) | ESP8266 paths (dropped) |
| `M5STACK_ATOM_S3` | defined | Pins and `Serial0` as above; LED buffer, `Wire`, `SHT4X.h`, `BMP280.h` included (`FastLED.h` itself is included in every build); LED active | `Serial` used for the heat pump with bitrate 0 (library picks 2400) and pins -1; serial debug is switched off when the heat pump connects; LED code is empty; `I2C_SDA`/`I2C_SCL` are **not** defined |
| `M5STACK_ENV_UNIT` | defined | Sensor objects, 5 s sampling, 30 s MQTT `environment` publish, "Environment" block on the status page | None of those exist. Requires `M5STACK_ATOM_S3`, otherwise the build fails |
| `DEBUG` | defined | `debugLogMessage()` active; `WebSerialLite` included, `/webserial` console route and a "WebSerialLite Console" menu button; `debug_mode_webserial` defaults to true; signature shows `/debug` | All log calls compile away, so the runtime "debug to serial/WebSerial" settings have no effect; no `/webserial` |
| `TESTING_WITHOUT_HVAC` | commented out | Fake heat-pump settings in the control handlers (see `build-and-config.md`); signature shows `test` instead of `prod` | Real `heatpumpSettings` used |
| `INCLUDE_LANGUAGE` | `de-DE` | Includes `languages/<value>.h` | Falls back to `languages/en-GB.h` |

Supported combinations for new work: only the shipped one (`M5STACK_ATOM_S3` + `M5STACK_ENV_UNIT`, language selectable), with `DEBUG` on or off. Other combinations either do not compile or are leftovers from the ESP8266 origin.

## Runtime states

| State | Enters when | What runs | Leaves when |
|---|---|---|---|
| Setup portal (`captive_portal_active`) | No SSID saved, or the join failed after 12 s | SoftAP named like the hostname, IP 192.168.1.1/24, WPA2 key = web login password if one is set, otherwise open. DNS answers every name with 192.168.1.1. HTTP serves `POST /saveWifi` and a catch-all initial-setup page (hostname, SSID, PSK form) to requests arriving on the AP interface; `DEBUG` builds also register the unauthenticated `/webserial` routes, but the catch-all page shadows them for AP clients. ENV sampling continues. No MQTT, no heat pump, no other pages. | The form is saved (writes `wifi.json`, then restarts), or 5 minutes pass with a saved `wifi.json` (watchdog restart to retry WiFi) |
| Normal | WiFi joined | All routes: root, control, setup pages, status, upgrade, reset, reboot, login. MQTT if configured. Heat pump. ENV unit. | Any settings save, reset, reboot, upgrade or MQTT `reboot` command restarts the device. WiFi lost for 5 minutes restarts it too |

Sub-states inside normal mode: MQTT not configured (skipped), MQTT connecting or connected, MQTT stopped after a configuration or server error (it stays stopped until reboot); heat pump connected or not (the "Control" menu button and the control page need it connected; connection retries every 60 s and each blocks the main task).

## Language mechanism

- **Compile-time only.** `INCLUDE_LANGUAGE` (an unquoted token such as `de-DE`) is turned into the include path `languages/<value>.h` by the macros `Q`, `QUOTE` and `INCLUDE_FILE`. One language per firmware image; no runtime switch, no HTML `lang` attribute.
- **Available files:** `da-DA`, `de-DE`, `en-GB`, `es-ES`, `fr-FR`, `it-IT`, `ja-JP`, `zh-CN` (only `en-GB` is the reference for the rewrite).
- **Shipped default is German.** `config.h` defines `de-DE` although its comment says the default is `en-GB`; `en-GB` is only used when the line is removed.
- **Strings** are `const char txt_*[] PROGMEM` arrays, printed with `FPSTR()` into `%s` placeholders of the HTML templates in `webserver/*.h`. The file must be UTF-8 (`°C`, `°F`).
- **Not translated** (hard-coded English): `JavaScript required!`, footer `E4M build`, the JSON replies `Settings applied.`, `No settings changed.`, `Settings saved, restarting.`, `Rebooting...`, the labels `WebSerialLite Console`, `HVAC unit not connected...`, `Please wait while the device reboots...`, and the units `rH`, `hPa`, `m`, `dBm`, `s` on the status page.

### Text keys by page, with dead strings

102 keys in `en-GB.h`; 79 are referenced, **23 are dead** (never referenced anywhere in the code).

| Group (comment in file) | Keys | Used by | Dead keys |
|---|---|---|---|
| Main Menu | 5 | root page | none |
| Setup Menu | 6 | setup page | none |
| Buttons | 5 | all pages (`txt_back`, `txt_save`), root (`txt_logout`), upgrade (`txt_upgrade`) | `txt_login` |
| Form choices | 15 | control, unit and others pages | none |
| Page Reboot, save & Resseting | 1 | wait spinner on every page | none |
| Page MQTT | 7 | MQTT page | none |
| Page Others | 8 | others page | `txt_others_haauto`, `txt_others_hatopic` (Home Assistant autodiscovery, left over from upstream) |
| Page Status | 14 | status page; the two unit symbols also on the control page | none |
| Page WIFI | 5 | WiFi page and setup portal | `txt_wifi_otap` |
| Page Control | 8 | control page | `txt_ctrl_temp` (replaced by `txt_ctrl_ctemp`) |
| Page Unit | 8 | unit page (`txt_username`, `txt_password` live here) | `txt_unit_steptemp` |
| Page Login | 3 | nothing | all 3: `txt_login_title`, `txt_login_success`, `txt_login_failure` |
| Page Upgrade | 3 | upgrade page | `txt_upgrade_start` |
| Page Upload | 11 | nothing | all 11: `txt_upload_nofile`, `_filetoolarge`, `_fileheader`, `_flashsize`, `_buffer`, `_failed`, `_aborted`, `_code`, `_error`, `_sucess`, `_refresh` |
| Page Init | 3 | setup portal (`txt_init_title`) | `txt_init_reboot_mes`, `txt_init_reboot` |

Two live keys (`txt_f_celsius`, `txt_f_fh`) are passed without `FPSTR()`; harmless on ESP32. The group name "Resseting" and the key `txt_upload_sucess` are typos in the source.

## Open questions

- Flash layout, partition scheme and RAM/PSRAM of the Lite are not in any local source; the Arduino IDE board options used for the shipped build are not recorded.
- Is 2048 baud a typo or deliberate? It cannot talk to a 2400-baud CN105 link; confirm on hardware that the later `sync()` reconnect at 2400 is what makes the device work.
- How the heat pump supplies power and level-shifts to the Atom S3 (the `config.h` comment only links to an external ESPHome file) is not documented.
- Whether GPIO38/39 are on the Lite's bottom header (M5 documentation, not in the local sources) and how the ENV unit is cabled to them.
- The hostname id is the last three MAC bytes in reverse order without zero padding (MAC `AA:BB:CC:11:22:33` gives `332211`; derivation from Arduino-ESP32 `getEfuseMac`, which returns the base MAC with byte 0 in the lowest position; not verified on a device); keep it if existing topics and hostnames must stay stable.
- Whether full-brightness LED output is intended (the M5 library caps its own driver at brightness 40 of 255).
