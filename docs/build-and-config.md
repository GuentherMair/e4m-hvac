# Legacy build configuration: macros, constants, libraries and globals

Inventory of everything the old Arduino sketch defines at compile time (macros, constants), the libraries it links, how its tab files depend on each other, and every global variable. Use it to decide what to port, replace or drop in the ESP-IDF rewrite.

ESP8266 branches are ignored throughout. Line numbers refer to the old files (`config.h`, `esp4mitsubishi.ino`, `0_helpers.ino` to `8_heatpump.ino`, `webserver/*.h`).

## Build prerequisites the repository does not record

The repository holds no build script, no `library.properties`-style manifest and no board settings. What is known or inferred:

| Item | Knowledge |
|---|---|
| Tool | Arduino IDE or arduino-cli with the Arduino-ESP32 core (version unknown). `.gitignore` ignores `build/`, so output was probably sent there. |
| Board | M5Stack Atom S3 (Lite), an ESP32-S3 board. The exact board entry is unknown. |
| ArduinoJson | Needs **7.x**: the code default-constructs `JsonDocument`, which version 6 forbids. The copy installed locally is 6.19.4 and would not compile the sketch, so another copy must have been used. |
| USB CDC | `Serial` must be the native USB port ("USB CDC On Boot: Enabled"), otherwise `Serial` and `Serial0` are the same UART and debug text would corrupt the heat-pump link (inferred). |
| Partitions | A scheme with a SPIFFS partition (config files) and OTA support (web firmware upgrade) is required (inferred). |
| Libraries | Installed by hand or by Library Manager; no versions are pinned (see the library table for the versions found locally). |

## Compile-time macros

| Macro | Value | Defined at | Meaning | Used in |
|---|---|---|---|---|
| `DEBUG` | defined (no value) | `config.h:28` | Enables debug logging, WebSerial console and default `debug_mode_webserial` = true. **On by default.** | `0_helpers.ino`, `5_webinterface.ino`, `webserver/menus.h`, `esp4mitsubishi.ino`, `config.h` |
| `M5STACK_ATOM_S3` | defined | `config.h:29` | Selects Atom S3 pins, `Serial0`, the LED buffer, `Wire` and sensor includes (`FastLED.h` itself is included in every build) | `config.h`, `esp4mitsubishi.ino`, `3_led.ino`, `8_heatpump.ino` |
| `M5STACK_ENV_UNIT` | defined | `config.h:30` | Compiles the ENV sensor code and the status-page block | `esp4mitsubishi.ino`, `4_environment.ino`, `5_webinterface.ino` |
| `TESTING_WITHOUT_HVAC` | commented out | `config.h:31` | Fake heat-pump data in two web handlers (see below) | `config.h`, `0_helpers.ino`, `5_webinterface.ino` |
| `INCLUDE_LANGUAGE` | `de-DE` (unquoted tokens) | `config.h:34` | Language file to include | `esp4mitsubishi.ino:46-50` |
| `Q(x)`, `QUOTE(x)`, `INCLUDE_FILE(x)` | stringify helpers | `config.h:92-94` | Build the string `"languages/<x>.h"` for `#include` | `esp4mitsubishi.ino:47` |
| `DEBUG_ACTIVE` | 1 or 0 | `config.h:97-101` | Compile-time constant derived from `DEBUG` | `debugLogMessage` |
| `debugLogMessage(s)` | function-like | `config.h:102` | `do { if (DEBUG_ACTIVE) logMessage(s); } while (0)`; the only caller of `logMessage()` | everywhere |
| `CONFIG_ASYNC_TCP_RUNNING_CORE=1` | expands to `=1` | `config.h:105` | Intended to pin the AsyncTCP task to core 1. **No effect and malformed** (see issue P-14). | nowhere |
| `UUID_STR_LEN` | 37 | `config.h:89` | Buffer size for `genUuid()` | `0_helpers.ino:26` (dead) |
| `LEDS_NUM` | 1 | `esp4mitsubishi.ino:9` | Number of LEDs | `esp4mitsubishi.ino`, `3_led.ino` |
| `LEDS_DATA_PIN` | 35 | `esp4mitsubishi.ino:10` | WS2812 data GPIO (defined in the sketch, not in `config.h`) | `3_led.ino:4` |
| `U_PART` | `U_SPIFFS` | `esp4mitsubishi.ino:24` | Update target when the upload file name contains `spiffs` | `5_webinterface.ino:494` |
| `ESP32` / `ESP8266` | set by the core | compiler | Chip family switch; only ESP32 matters | many `#ifdef`s |

## Constants in `config.h`

`PROGMEM` expands to nothing on Arduino-ESP32, so it has no effect here (issue P-13).

| Name | Value | Meaning | Used in |
|---|---|---|---|
| `hvac_serial` | `&Serial0` (Atom S3) / `&Serial` | UART object for the heat pump (mutable pointer) | `8_heatpump.ino:15` |
| `HVAC_BITRATE` | **2048** (Atom S3) / 0 | Baud rate. Defect: CN105 is 2400 8E1; 0 lets the library choose 2400 and retry at 9600. With 2048 the first connect fails and a later `sync()` recovers (issue P-01) | `8_heatpump.ino:15` |
| `HVAC_RX_PIN` | 2 (Atom S3) / -1 | UART RX GPIO | `8_heatpump.ino:15` |
| `HVAC_TX_PIN` | 1 (Atom S3) / -1 | UART TX GPIO | `8_heatpump.ino:15` |
| `I2C_SDA`, `I2C_SCL` | 38, 39 (only defined for Atom S3) | ENV unit I2C pins | `4_environment.ino:7,16` |
| `WIFI_JSON` | `/wifi.json` | WiFi settings file | `1_`, `2_` settings tabs |
| `MQTT_JSON` | `/mqtt.json` | MQTT settings file | same |
| `UNIT_JSON` | `/unit.json` | Unit/login settings file | same |
| `OTHERS_JSON` | `/others.json` | Debug and device-height settings file | same |
| `WIFI_RETRY_INTERVAL_MS` | 300000 (5 min) | Reboot delay when WiFi is lost or the device sits in AP mode | `esp4mitsubishi.ino:195`, `7_wifi.ino:22` |
| `WIFI_TIMEOUT_MS` | 12000 | Station join timeout | `7_wifi.ino:50` |
| `MQTT_RETRY_INTERVAL_MS` | 1000 | Pause between MQTT reconnect rounds | `esp4mitsubishi.ino:218` |
| `MQTT_STATUS_UPDATE_INTERVAL_MS` | 30000 | Minimum gap between heat-pump `status` publishes | `8_heatpump.ino:26` |
| `MQTT_ENVUNIT_REFRESH_MS` | 30000 | ENV publish period | `4_environment.ino:44` |
| `ENVUNIT_REFRESH_MS` | 5000 | ENV sensor read period | `4_environment.ino:32` |
| `HP_RETRY_INTERVAL_MS` | 60000 | Heat-pump reconnect period; also shown on the status page in seconds | `esp4mitsubishi.ino:211`, `5_webinterface.ino:201` |
| `REBOOT_TIMEOUT_S` | `"3"` (string) | Seconds the browser waits before navigating after a save, injected into the JavaScript template | `5_webinterface.ino` (js_submit) |
| `HP_MIN_TEMPERATURE`, `HP_MAX_TEMPERATURE` | 16, 31 | Allowed set-point range in °C; matches the `HeatPump` library `TEMP_MAP` | `esp4mitsubishi.ino:113-114`, `2_saveSettings.ino` |
| `HOSTNAME_PREFIX` | `"HVAC_"` | Default hostname prefix; also the setup access-point SSID | `esp4mitsubishi.ino:144`, `7_wifi.ino:17` |
| `DNS_PORT` | 53 | Captive-portal DNS port | `esp4mitsubishi.ino:166` |
| `ACCESS_POINT_IP` | 192.168.1.1 | Setup AP address, also gateway and DNS answer | `esp4mitsubishi.ino:166`, `7_wifi.ino:24` |
| `ACCESS_POINT_NETMASK` | 255.255.255.0 | Setup AP netmask | `7_wifi.ino:24` |
| `uuid_t` | `uint8_t[16]` | Type for `genUuid()` | dead |

### Constants shared from `webserver/common.h`

`MQTT_STATUS_AVAILABLE` = `"online"` and `MQTT_STATUS_UNAVAILABLE` = `"offline"` (availability payloads, used by the MQTT code). `WEBPAGE_OPTION_SELECTED` = `" selected"` is never used. The form-field names (`SAVE_*`, `CHANGE_*`, `UNIT_USERNAME`, `UNIT_PASSWORD`) live in `webserver/pages.h`.

### Numbers hard-coded in the code

| Value | Where | Meaning |
|---|---|---|
| 115200 | `esp4mitsubishi.ino` `setup()` | Debug serial baud (ignored by USB-CDC) |
| 80 | `esp4mitsubishi.ino:77` | HTTP port |
| 1024 | `1_loadSettings.ino` (four times) | Maximum accepted settings-file size in bytes |
| 1883 | `2_saveSettings.ino:25` | Default MQTT port when the field is empty |
| 5 retries (6 `connect()` calls), 10 ms apart | `6_mqtt.ino:26,30` | Blocking MQTT connect round |
| 400000 | `4_environment.ino:7,16` | I2C clock in Hz; sensor addresses come from library macros `SHT40_I2C_ADDR_44` (0x44) and `BMP280_I2C_ADDR` (0x76) |
| 250 ms, 250 ms | `3_led.ino:14,17` | Red LED on/off while joining WiFi |
| 10 ms, 500 ms | `7_wifi.ino:43,88` | WiFi mode settle delay; IP-wait poll |
| 1000 ms | `0_helpers.ino:79` | Signature refresh period |
| 1.8, 32 | `0_helpers.ino:85,93` | °C/°F conversion; °F rounded to whole degrees |
| 101325, 6.5, 288150, 5.255 | `1_loadSettings.ino:166` | Expected-pressure formula |

## Library dependencies

Versions are those installed on the author's machine when this was written; the project pins nothing.

| Library (header) | Version seen | Role in the old firmware | Licence | In ESP-IDF |
|---|---|---|---|---|
| FastLED (`FastLED.h`) | 3.10.2 | One WS2812 on GPIO35 through `NEOPIXEL` (GRB), RMT backend | MIT | Replace with the `led_strip` component |
| M5Unit-ENV (`SHT4X.h`, `BMP280.h`) | 1.3.1 | SHT40 and BMP280 drivers on `Wire`. Its manifest lists M5UnitUnified, M5Utility, M5HAL, bsec2 and BME68x as dependencies that must be installed even though only two files are used | MIT | Replace with small own drivers on the IDF I2C master driver |
| `Wire` (core) | core | I2C bus | core | IDF `i2c_master` |
| HeatPump (`HeatPump.h`, SwiCago) | 1.0.0 | CN105 protocol: connect, packets, settings and status structs, callbacks. `connect()` and `update()` block with `delay()` | file headers say LGPL-2.1+, README says LGPL, the `LICENSE` file is GPLv3 | **Not replaceable by a built-in.** Port the protocol logic onto the IDF `uart` driver, non-blocking |
| PubSubClient (`PubSubClient.h`) | 2.8 | MQTT 3.1.1 client, QoS 0 publish, 256-byte packet buffer, 15 s keep-alive and socket timeout | MIT | Replace with the built-in `mqtt` (esp-mqtt) component |
| ArduinoJson (`ArduinoJson.h`) | 7.x needed (6.19.4 found) | Settings files, MQTT payloads, command parsing | MIT | Replace with the built-in `json` (cJSON) component, or keep it as a component |
| ESPAsyncWebServer (`ESPAsyncWebServer.h`) | 3.2.4 (mathieucarbou fork) | Asynchronous HTTP server, form parameters, Digest/Basic authentication helpers, streamed pages, upload callback | LGPL-3.0 | Replace with the built-in `esp_http_server` |
| Async_TCP (`AsyncTCP.h`) | 3.4.7 | TCP layer for the above; `async_tcp` task priority 10, 16 KB stack, core not pinned (-1 = any core) | LGPL-3.0 | Not needed once `esp_http_server` is used |
| DNSServer (core) | core | Wildcard DNS for the captive portal | core | No built-in; write a small UDP responder |
| WebSerialLite (`WebSerialLite.h`, `DEBUG` only) | 2.3.0 | Browser console at `/webserial`, no authentication configured | GPL-3.0 | Drop, or provide a WebSocket log stream on `esp_http_server`; mind the GPL |
| SPIFFS, FS (core) | core | Four JSON files | core | Use NVS for settings, or LittleFS/SPIFFS through the IDF VFS (SPIFFS is deprecated) |
| Update (core) | core | Web firmware upgrade (firmware or SPIFFS image) | core | `esp_ota_ops` with two OTA slots, `esp_https_ota` |
| WiFi, WiFiClient (core) | core | Station, SoftAP, TCP socket for MQTT | core | `esp_wifi` + `esp_netif` |
| WiFiUdp, ESPmDNS (core) | core | Included, **never used** (mDNS is never started) | core | `mdns` component if wanted |
| `esp_system.h` | core | `esp_fill_random` for the unused `genUuid()` | core | `esp_random.h` |
| `math.h` | libc | `round`, `roundf`, `pow` | libc | same |

Libraries gathered only for the planned ENV Pro work (not used by the old firmware): `bsec2` 1.10.2610 (Bosch binary), `BME68x Sensor library` 1.3.40408. See `environment-sensors.md`.

## `.gitignore`

```text
.DS_Store
build/
```

macOS Finder metadata and a `build/` output folder. Nothing else (secrets, IDE files, binaries) is excluded, and there is no `build/` content in the repository. `webserver/.DS_Store` is nevertheless tracked.

## `TESTING_WITHOUT_HVAC`

Purpose: develop and test the web UI on a bare board without a heat pump. The control page normally exists only when the heat pump is connected (`/control` redirects to `/status` otherwise), so without a fake data source the page and its form could not be exercised.

What the macro does when defined:

- `config.h` declares `struct tempHeatpumpSettings` with the same fields the handlers read: `power`, `mode`, `fan`, `vane`, `wideVane` (C strings) and `temperature` (float).
- `handleControl` fills it with constants: power `ON`, mode `AUTO`, temperature 24.5, fan `AUTO`, vane `SWING`, wide vane `SWING`, room temperature 25.0 °C, and skips the "heat pump not connected" redirect.
- `handleChangeControls` compares the posted form against these constants, never calls `hp.set*()` and never publishes to MQTT, but still replies "applied" or "no changes".
- The signature suffix changes from `prod` to `test`.

What it does **not** do (defect; intended: a real mock backend):

- `setup()` still calls `initHeatPump()`, and `loop()` still calls `hp.sync()`. Without a heat pump each attempt blocks the main task for at least about 2 s (library settle delay plus read wait), once at boot and then every 60 s.
- The root page still hides the "Control" button because `hp.isConnected()` is false; the page is reachable only by typing `/control`.
- The fake values are constants: a "change" is never reflected on the next page load.
- MQTT `set` commands still go to the real `hp` object.

## Include order and tab-file dependencies

The Arduino builder concatenates `esp4mitsubishi.ino` first and then the other `.ino` files in alphabetical order, so the numeric prefixes only make the order explicit. It generates function prototypes automatically; an ESP-IDF rewrite needs real headers. Types used in function signatures (`CRGB`, `heatpumpSettings`, `heatpumpStatus`) must be visible before the generated prototypes, which they are because the main file includes the libraries.

| Order | File | Needs from earlier files | Provides |
|---|---|---|---|
| 1 | `esp4mitsubishi.ino` | `config.h` (first include, relies on Arduino types being pre-included), then `webserver/common.h`, `js.h`, `pages.h`, `menus.h` (`menus.h` needs `DEBUG` from `config.h`), libraries, then the language file, then all globals | Globals, `setup()`, `loop()` |
| 2 | `0_helpers.ino` | globals (`debug_mode_*`, `use_fahrenheit`, `signature`, uptime vars), WebSerial (debug) | `logMessage`, `getId`, `genUuid`, `restart`, `getTemperatureScale`, `updateSignature`, `convertCelsiusToLocalUnit`, `convertLocalUnitToCelsius` |
| 3 | `1_loadSettings.ino` | SPIFFS, ArduinoJson, file-name constants, globals | `loadSettingsWifi`, `loadSettingsMqtt`, `loadSettingsUnit`, `loadSettingsOthers` |
| 4 | `2_saveSettings.ino` | same, plus `HP_MIN/MAX_TEMPERATURE` | `saveSettingsWifi`, `saveSettingsMqtt`, `saveSettingsUnit`, `saveSettingsOthers` |
| 5 | `3_led.ino` | FastLED `CRGB`, `leds`, `LEDS_*` (declared in the main file inside the Atom S3 block) | `initLed`, `flashLedWifiConnecting`, `setLedColor` |
| 6 | `4_environment.ino` | `sht4`, `bmp`, `I2C_*`, helpers, `mqtt_client` | `initEnvironmentSensors`, `sampleEnvironmentData` |
| 7 | `5_webinterface.ino` | templates and text keys, `hp`, `signature`, savers, `restart` | route registration and all page/form handlers, captive-portal handler, upgrade handler |
| 8 | `6_mqtt.ino` | `hp`, topics, converters, `restart` | `initMqtt`, `mqttConnect`, `mqttCallback`, publishers |
| 9 | `7_wifi.ino` | LED functions, `getId`, globals | `setWifiHostname`, `initWifi`, `connectWifi` |
| 10 | `8_heatpump.ino` | `hp`, `hvac_serial`, `HVAC_*`, MQTT publishers | `initHeatPump`, `hpSettingsChanged`, `hpStatusChanged` |

Call graph in short: `setup()` calls 4 (sensors), 3 (LED), 0 (`getId`), 1 (load), 7 (WiFi, which calls 3 for flashing), 5 (routes), 6 (MQTT), 8 (heat pump, which calls 6). `loop()` calls 4 (sampling), 0 (signature, restart), 8 and 6.

Other file-level facts: the language file is included after the libraries because it holds only strings; `webserver/*.h` are plain string constants and `printf` templates with `%s`/`%%` placeholders; none of the headers has include guards because each is included once.

## Global variables by concern

Persisted values are loaded from the four JSON files at boot; every settings save restarts the device. Types: `S` = Arduino `String`.

### Feature and state flags

| Name | Type | Initial | Persisted as | Notes |
|---|---|---|---|---|
| `debug_mode_serial` | bool | true | `others.json` `debug_mode_serial` (`"ON"`/`"OFF"`) | Forced false for non-Atom builds when the HVAC connects |
| `debug_mode_webserial` | bool | true if `DEBUG` else false | `others.json` | Inert without `DEBUG` |
| `debug_mode_mqtt` | bool | false | `others.json`, and the MQTT command `debug` | Sends log lines to `debug/log` |
| `debug_mode_packets` | bool | false | `others.json` | Sends raw HVAC packets to `debug/packets` |
| `device_height` | int | 0 | `others.json` `device_height` (int) | Metres |
| `pressure_at_device_height` | float | 0.0 | computed at boot | Pa; stays 0 if `others.json` is absent |
| `remote_temp_active` | bool | false | none | **Unused** |
| `use_fahrenheit` | bool | false | `unit.json` `hp_temp_unit` (`"C"`/`"F"`) | |
| `support_heat_mode` | bool | true | `unit.json` `support_heat_mode` (`"all"`/`"nht"`) | `"nht"` disables HEAT |
| `captive_portal_active` | bool | false | none | Set when `initWifi()` fails |
| `has_wifi_config`, `has_mqtt_config` | bool | false | none | True when the file exists and could be read |

### Timers (all `unsigned long`, initial 0)

`wifi_timeout`, `signature_timeout`, `last_mqtt_retry`, `hp_connection_retry`, `hp_last_status_update`, `envunit_timeout`, `mqtt_envunit_timeout`, and the uptime split `uptime`, `uptime_s`, `uptime_m`, `uptime_h`, `uptime_d`. Most hold an absolute `millis()` deadline compared with `>` (wrap problem, issue P-03).

### Identity, WiFi and login

| Name | Type | Initial | Persisted as | Notes |
|---|---|---|---|---|
| `hostname` | S | `""`, then `HVAC_<id>` | `wifi.json` `hostname` | Also the AP SSID and the MQTT client id |
| `ap_ssid`, `ap_pwd` | S | `""` | `wifi.json` `ap_ssid`, `ap_pwd` | **Name misleads**: SSID and key of the network to join, not of the setup AP |
| `login_username`, `login_password` | S | `""` | `unit.json` | Web login (Digest challenge, Basic also accepted, never enforced); the password also becomes the setup-AP WPA2 key |
| `signature` | S | `""` | none | Footer text, rebuilt every second |
| `session_id` | S | `""` | none | **Unused** |

### MQTT

| Name | Type | Initial | Persisted as |
|---|---|---|---|
| `mqtt_topic` | S | `"mitsubishi2mqtt"` | `mqtt.json` `mqtt_topic` |
| `mqtt_fn` | S | empty, set to the hostname while loading | `mqtt.json` `mqtt_fn` (friendly name) |
| `mqtt_server`, `mqtt_port`, `mqtt_username`, `mqtt_password` | S | empty | `mqtt.json` (port stored as a string, default `"1883"` when saved empty) |
| `mqtt_set_topic`, `mqtt_availability_topic`, `mqtt_environment_topic`, `mqtt_settings_topic`, `mqtt_status_topic`, `mqtt_debug_log_topic`, `mqtt_debug_pckts_topic`, `mqtt_debug_network_topic` | S | empty | built by `initMqtt()` as `<mqtt_topic>/<mqtt_fn>/<suffix>` with suffixes `set`, `availability`, `environment`, `settings`, `status`, `debug/log`, `debug/packets`, `debug/network` |

### Network objects

`server` (`AsyncWebServer(80)`), `esp_client` (`WiFiClient`), `mqtt_client` (`PubSubClient` on `esp_client`), `dns_server` (`DNSServer`). All are file-scope objects constructed before `setup()`.

### Heat pump

| Name | Type | Initial | Notes |
|---|---|---|---|
| `hp` | `HeatPump` | default | The library object; callbacks set in `initHeatPump()` |
| `hvac_serial` | `HardwareSerial*` | `&Serial0` | Defined in `config.h` |
| `hp_min_temp`, `hp_max_temp` | uint8_t | 16, 31 | `unit.json` `hp_min_temp`, `hp_max_temp` (stored as strings of whole °C) |

### ENV unit (only when `M5STACK_ENV_UNIT`)

`sht4` (`SHT4X`), `bmp` (`BMP280`), `has_sht4_envunit`, `has_bmp_envunit` (bool, false), `env_humidity`, `env_temperature`, `env_pressure`, `env_altitude` (float, 0.0). `env_temperature` already holds the unit-converted value.

### LED

`leds[LEDS_NUM]` (`CRGB`), declared inside the Atom S3 block.

## Open questions

- Exact Arduino-ESP32 core version and board options used for released builds.
- Which ArduinoJson 7.x release was used; `containsKey()` is deprecated in 7 and removed in later majors, so the version matters.
- Licence of the `HeatPump` library (headers, README and `LICENSE` disagree) and whether WebSerialLite (GPLv3) was compatible with the project licence.
- Whether the `CONFIG_ASYNC_TCP_RUNNING_CORE=1` line ever had an effect on the author's setup.
- Whether `INCLUDE_LANGUAGE de-DE` in the committed `config.h` is the intended release language.
