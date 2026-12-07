# Legacy settings storage: four JSON files on SPIFFS

The old firmware keeps all configuration in four small JSON files on the SPIFFS partition, loaded once at boot and rewritten wholesale by the web form save handlers, each followed by a reboot. Nothing is applied at runtime; nothing is validated beyond a few clamps; secrets are stored and logged in plaintext.

Sources: `1_loadSettings.ino`, `2_saveSettings.ino`, `5_webinterface.ino` (save handlers), `esp4mitsubishi.ino` (defaults), `config.h` (file names, limits). Companion files: `web-interface-legacy.md` (forms), `networking.md`, `issues.md`.

## Quick facts

| Item | Value |
|---|---|
| Filesystem | SPIFFS (Arduino), mounted at boot; if mounting fails the partition is formatted but **not mounted again in that boot** |
| Files | `/wifi.json`, `/mqtt.json`, `/unit.json`, `/others.json` (leading slash on ESP32) |
| Encoding | compact JSON, no trailing newline, written with ArduinoJson `serializeJson` (keys in insertion order) |
| Read limit | file size > 1024 bytes is refused at load (loader returns false, settings treated as absent) |
| Write limit | none; the save path does not check the size it writes |
| JSON library | ArduinoJson **7.x API** (`JsonDocument` without template argument). The copy installed in `~/Documents/Arduino/libraries` is 6.19.4, which cannot compile this code; archives 7.1.0 to 7.4.2 are staged in `~/Library/Arduino15`. Exact build version unknown. |
| When read | once in `setup()`, order wifi, mqtt, unit, others |
| When written | on `POST /saveWifi`, `/saveMqtt`, `/saveUnit`, `/saveOthers`; each rewrites its whole file, then the device restarts immediately |
| Factory reset | `/reset` formats the whole SPIFFS partition (all four files at once) |

Loader behaviour common to all four files:

- Missing file or open failure: loader returns false, in-memory defaults stay.
- File present: loader reads exactly `size` bytes into a heap buffer **without a terminating NUL** and parses it as a C string. JSON parse errors are not checked; a corrupt file yields defaults or only the keys parsed before the error (ArduinoJson 7 keeps what it parsed), and the loader still returns true.
- Per key: `if key exists, assign` (strings via `as<String>()`, so a JSON number in a string slot is converted). Unknown keys are ignored. Missing keys keep the default.
- Return value only matters for wifi (`has_wifi_config`) and mqtt (`has_mqtt_config`). It means "file exists and is at most 1024 bytes", not "settings are usable" (an empty SSID or empty MQTT host still counts as configured).

## wifi.json: network to join and hostname

Example (compact in the file): `{"hostname":"HVAC_a1b2c3","ap_ssid":"MyHomeNet","ap_pwd":"secret"}`

| Key | Stored type | Default when absent | Form field | Validation on save | Runtime variable |
|---|---|---|---|---|---|
| `hostname` | string | `HVAC_<id>` (see `networking.md`) | `hn` | none; empty string is saved and then **overrides** the default | `hostname` |
| `ap_ssid` | string | `""` | `ssid` | none | `ap_ssid` |
| `ap_pwd` | string | `""` | `psk` | none | `ap_pwd` |

Naming trap: `ap_ssid` and `ap_pwd` are the credentials of the **access point to join** (the user's router), not the device's own soft-AP. The device's own AP uses the hostname as SSID and the login password as WPA2 key.

Readers/writers: written by `saveWifiSettings` (also reachable from the captive portal); read by `setup()`. Consumers: Wi-Fi station connect, hostname for DHCP, soft-AP SSID, page title and heading of every HTML page, MQTT client id, default MQTT friendly name, MQTT debug network info (`SSID`). A non-empty `ap_ssid` is the only thing that makes the firmware attempt a station connection.

Behaviours to note: the load sets `ap_ssid` and `ap_pwd` to empty before reading. A failed station connect resets the in-memory `hostname` to the default (the file keeps the custom value). On the captive page the hostname is therefore prefilled with the default, and saving from the portal overwrites a custom hostname. An empty hostname combined with an empty SSID leaves no setup AP at all (the soft-AP SSID is the hostname and the core refuses an empty one), see `networking.md`.

## mqtt.json: broker connection and topic

Example: `{"mqtt_fn":"HVAC_a1b2c3","mqtt_server":"192.168.1.10","mqtt_port":"1883","mqtt_username":"u","mqtt_password":"p","mqtt_topic":"mitsubishi2mqtt"}`

| Key | Stored type | Default when absent | Form field | Validation on save | Runtime variable |
|---|---|---|---|---|---|
| `mqtt_fn` | string | the hostname at load time | `fn` | none; empty is saved and kills the default | `mqtt_fn` |
| `mqtt_server` | string | `""` | `mh` | none | `mqtt_server` |
| `mqtt_port` | **string** | `""` | `ml` | empty becomes `"1883"`; no numeric or range check; consumers use `atoi` so garbage becomes 0 | `mqtt_port` |
| `mqtt_username` | string | `""` | `mu` | none | `mqtt_username` |
| `mqtt_password` | string | `""` | `mp` | none | `mqtt_password` |
| `mqtt_topic` | string | `mitsubishi2mqtt` | `mt` | none; empty is saved and kills the default | `mqtt_topic` |

Readers/writers: written by `saveMqttSettings`; read by `setup()`; consumed by `initMqtt` (server, port, topic prefix, friendly name in every topic path) and `mqttConnect` (credentials). The MQTT client id is the **hostname**, not the friendly name. Topics derived: `<topic>/<fn>/set`, `availability`, `environment`, `settings`, `status`, `debug/log`, `debug/packets`, `debug/network`. MQTT starts at boot only if the file exists (`has_mqtt_config`); an empty host does not prevent the attempt.

## unit.json: temperature, limits, heat support and the web login

Example: `{"hp_temp_unit":"C","hp_min_temp":"16","hp_max_temp":"31","support_heat_mode":"all","login_username":"","login_password":""}`

| Key | Stored type | Default when absent | Form field | Validation / clamping on save | Runtime variable |
|---|---|---|---|---|---|
| `hp_temp_unit` | string | runtime default Celsius | `tu` | empty becomes `"C"`; any other string is stored as given. Load: Fahrenheit iff value equals `"F"` | `use_fahrenheit` |
| `hp_min_temp` | **string** holding an integer | runtime default 16 | `min` | see below | `hp_min_temp` (uint8) |
| `hp_max_temp` | **string** holding an integer | runtime default 31 | `max` | see below | `hp_max_temp` (uint8) |
| `support_heat_mode` | string | runtime default true | `md` | empty becomes `"all"`; any other string stored as given. Load: heat supported iff value is not `"nht"` | `support_heat_mode` |
| `login_username` | string | `""` | `username` | none | `login_username` |
| `login_password` | string | `""` | `password` | none; **empty disables web authentication** | `login_password` |

Limits on save (constants `HP_MIN_TEMPERATURE` = 16, `HP_MAX_TEMPERATURE` = 31, Celsius):

| Step | Minimum | Maximum |
|---|---|---|
| Input from form | posted in the **currently active unit**, converted to Celsius with the **runtime** unit (not the newly posted `tu`), converted value rendered as a decimal string | same |
| Parse | `toInt()` of that string (truncates), assigned to an 8-bit unsigned (wraps modulo 256) | same |
| Out of range | below 16: set to 16. Above 31: set to **16** (not clamped to 31) | above 31: set to 31. Below 16: set to **31** (not clamped to 16) |
| Ordering | no check that min is not greater than max | |

The values are written back as strings (`"16"`); the loader reads them with `as<uint8_t>()`, which converts numeric strings. No bound check on load.

Readers/writers: written by `saveUnitSettings`; read by `setup()`. Consumers: control page, `/cc`, MQTT `temperature` command and all MQTT/web temperature output, environment sensor temperature, AP password (login password), HTTP authentication.

## others.json: debug switches and installation height

Example: `{"debug_mode_serial":"ON","debug_mode_webserial":"ON","debug_mode_mqtt":"OFF","debug_mode_packets":"OFF","device_height":0}`

| Key | Stored type | Default when absent | Form field | Validation on save | Runtime variable |
|---|---|---|---|---|---|
| `debug_mode_serial` | string | runtime default ON | `serial` | none; stored as posted. Load: ON iff value equals `"ON"` (an empty or odd string means OFF) | `debug_mode_serial` |
| `debug_mode_webserial` | string | ON in DEBUG builds, OFF otherwise | `webserial` | same | `debug_mode_webserial` |
| `debug_mode_mqtt` | string | OFF | `mqtt` | same | `debug_mode_mqtt` |
| `debug_mode_packets` | string | OFF | `packets` | same | `debug_mode_packets` |
| `device_height` | **integer** | 0 | `height` | `toInt()`; garbage becomes 0; negative and huge values accepted | `device_height` |

`device_height` (metres above sea level) feeds a derived value computed only when the file loads: expected pressure `roundf(101325 * (1 - 6.5 * h / 288150) ^ 5.255)` in pascal. It becomes NaN at about 44330 m and above. Without the file the derived value stays 0.0 instead of 101325, so the status page shows 0.00 hPa until the others form is saved once.

Readers/writers: written by `saveOtherSettings`; read by `setup()`. The MQTT `debug` command can change `debug_mode_mqtt` at runtime without persisting it.

## Mixed concerns

| Concern | Where it hides |
|---|---|
| Web login username and password | `unit.json`, next to temperature limits; the Unit form re-posts them, so changing the unit without retyping the password keeps it only because the form is pre-filled with it |
| AP password | not stored; equals `login_password` at boot (empty means an open AP) |
| Hostname | in `wifi.json`, but also the AP SSID, page title, MQTT client id and MQTT friendly-name default |
| Temperature unit | `unit.json`, but also converts the environment sensor temperature and MQTT payloads |
| Hardware/model capability (`support_heat_mode`, min/max) | stored as "unit" preferences and only enforced in the web UI (and min/max also in `/cc` and MQTT), not by the HVAC driver |
| Sensor calibration (`device_height`) | stored with debug switches |
| Missing form fields | a save handler treats an absent POST field as an empty string and writes it. A request without `password` blanks the password and disables authentication; without `serial` it stores an empty (OFF) value |
| Wi-Fi driver credentials | the Arduino Wi-Fi driver also keeps the station SSID and key in its own NVS storage (persistence is on by default and only disabled in the AP branch, after the driver was initialised); `/reset` does not touch NVS |

## What is logged

Compiled in only for `DEBUG` builds (defined in `config.h`; the log macro compiles to nothing otherwise). Output goes to USB serial if `debug_mode_serial` (default ON) and to the WebSerial websocket if `debug_mode_webserial` (default ON in DEBUG builds; the websocket has no authentication).

| Moment | Logged, in plaintext |
|---|---|
| Save handlers (`/save*`) | every posted value, including the MQTT password, the login password and the Wi-Fi PSK |
| Save functions | every value written, again including all secrets |
| Loaders at boot | every loaded value between `START DEBUG` and `END/STOP DEBUG` banners, including the Wi-Fi PSK, MQTT password and login password |
| `checkLogin()` failure | `Unauthenticated user!` |
| Control handlers | HVAC power, mode, temperature, fan, vane, wide vane, room temperature |

Credentials in HTTP requests are not logged.

## Runtime-only state worth knowing

| Variable | Meaning | Initial value / source |
|---|---|---|
| `captive_portal_active` | set when station connect failed or was skipped; switches `setup()` to portal mode and makes `loop()` only serve DNS | false |
| `has_wifi_config`, `has_mqtt_config` | file exists and is within the size limit | false |
| `use_fahrenheit`, `support_heat_mode` | derived from unit file | false, true |
| `hp_min_temp`, `hp_max_temp` | Celsius limits | 16, 31 |
| `pressure_at_device_height` | derived from `device_height` at load of `others.json` only | 0.0 |
| `debug_mode_*` | debug switches | see others.json |
| `hostname`, `ap_ssid`, `ap_pwd` | network identity | see wifi.json |
| `mqtt_*` strings, derived topic strings | from mqtt.json; topics built in `initMqtt` | see mqtt.json |
| `signature` (and `uptime*`) | footer text, rebuilt at most once per second | built in `setup()` |
| `wifi_timeout`, `signature_timeout`, `hp_connection_retry`, `last_mqtt_retry`, `hp_last_status_update`, `envunit_timeout`, `mqtt_envunit_timeout` | `millis()`-based deadlines | 0 |
| `env_humidity`, `env_temperature`, `env_pressure`, `env_altitude`, `has_sht4_envunit`, `has_bmp_envunit` | environment sensor values and presence | 0 / false |
| `session_id`, `remote_temp_active`, `genUuid()` | declared, never used | dead |

Fixed constants (`config.h`): station connect timeout 12 s, Wi-Fi retry/AP restart interval 5 min, MQTT retry 1 s, MQTT status publish and environment publish 30 s, environment sample 5 s, HVAC retry 60 s, web redirect delay 3 s, hostname prefix `HVAC_`, AP IP `192.168.1.1/24`, DNS port 53, HVAC temperature range 16 to 31 Celsius.

## Notes for importing old files

Accept these quirks if an import path is built: numbers may be strings (`hp_min_temp`, `hp_max_temp`, `mqtt_port`); booleans are the strings `"ON"`/`"OFF"` (debug flags), `"F"`/`"C"` (unit) and `"all"`/`"nht"` (heat mode); unknown values map silently to the "other" state (anything except `"F"` is Celsius, anything except `"nht"` supports heat, anything except `"ON"` is off); a present-but-empty `hostname`, `mqtt_fn` or `mqtt_topic` means empty, not default.

## Open questions

- Exact ArduinoJson version of the last working build (code requires 7.x; local library folder holds 6.19.4).
- Whether any real device holds `others.json` files with `debug_mode_*` values other than `ON`/`OFF` (cannot be determined from the sources).
- Whether the first save after a fresh flash is lost: `setup()` formats a failed mount without remounting, so the first `/save*` after flashing a blank partition would fail to open its file. Plausible from the source, not tested.
