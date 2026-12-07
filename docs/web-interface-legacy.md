# Legacy web interface: routes, pages and browser behaviour

Everything the old firmware's web UI did, as observed in `5_webinterface.ino` and `webserver/*.h`. The UI is plain HTTP on port 80, fully server-rendered HTML with a few inline scripts, no JSON API, no cookies, no static files. **Authentication in the legacy code never actually blocks a request** (see [Authentication as implemented](#authentication-as-implemented)); the "Auth" column below shows what the code attempts, not what it enforces.

Companion files: `settings-storage.md` (what the forms persist), `networking.md` (Wi-Fi, auth model, OTA internals), `issues.md` (defects).

Build facts that change the UI: `DEBUG` is defined in `config.h` (adds WebSerial menu entry/routes), `M5STACK_ENV_UNIT` is defined (adds the Environment block on the status page), `TESTING_WITHOUT_HVAC` is commented out (fake HVAC data on the control page). The shipped language is `de-DE`, not en-GB (see [UI text inventory](#ui-text-inventory-by-page)).

## Route table

Legend for the Auth column: **checkLogin** = handler calls `checkLogin()` first (defective, never blocks); **none** = no auth code at all.

| Path | Methods | Auth | Purpose | Request fields | Response |
|---|---|---|---|---|---|
| `/` | any | checkLogin | Main menu | none | HTML 200 |
| any unknown path | any | checkLogin | Same page as `/` (catch-all, not a 404) | none | HTML 200 |
| `/control` | GET | checkLogin | Control page. If HVAC not connected: redirect | none | HTML 200, or 302 (see below) |
| `/cc` | POST | checkLogin | Apply control values | `temp`, `power`, `mode`, `fan`, `vane`, `widevane` (all optional) | JSON 200, or no response at all |
| `/setup` | GET | checkLogin | Setup sub-menu | none | HTML 200 |
| `/mqtt` | any | checkLogin | MQTT form | none | HTML 200 |
| `/saveMqtt` | POST | checkLogin | Persist MQTT settings, reboot | `fn`, `mh`, `ml`, `mu`, `mp`, `mt` | JSON 200, then reboot |
| `/wifi` | any | checkLogin | Wi-Fi form | none | HTML 200 |
| `/saveWifi` | POST | checkLogin | Persist Wi-Fi settings, reboot (also served in captive mode) | `hn`, `ssid`, `psk` | JSON 200, then reboot |
| `/unit` | any | checkLogin | Unit form | none | HTML 200 |
| `/saveUnit` | POST | checkLogin | Persist unit settings incl. login, reboot | `tu`, `min`, `max`, `md`, `username`, `password` | JSON 200, then reboot |
| `/others` | any | checkLogin | Others form | none | HTML 200 |
| `/saveOthers` | POST | checkLogin | Persist debug/height settings, reboot | `serial`, `webserial`, `packets`, `mqtt`, `height` | JSON 200, then reboot |
| `/status` | GET | checkLogin | Status page | none | HTML 200 |
| `/upgrade` | GET | checkLogin | Firmware upload form | none | HTML 200 |
| `/upgradeStart` | POST | checkLogin in upload callback (ignored) | Receive firmware/filesystem image | multipart file part (browser sends name `upload`) | 302 after last chunk, then reboot on success |
| `/reset` | any | **none** | Format filesystem (factory reset), reboot | none | `text/plain` `{"msg": "Rebooting..."}`, then reboot |
| `/reboot` | any | **none** | Reboot | none | `text/plain` `{"msg": "Rebooting..."}`, then reboot |
| `/login` | GET | own check (defective) | Force a credential prompt, then redirect to `/`. Not linked from any page | none | 302 to `/` |
| `/webserial` | GET | **none** | DEBUG builds only. Gzip HTML console (WebSerialLite) | none | HTML 200 |
| `/webserialws` | WebSocket | **none** | DEBUG builds only. Log stream; incoming text is echoed back to the console | WS frames | WS |

Matching rules (ESPAsyncWebServer 3.2.4):

- A route matches the exact path or the path plus `/` and anything after it (`/status/x` hits `/status`). Matching is case-sensitive; the query string is not part of the path.
- Routes registered with a method (`GET`/`POST`) do not match other methods. Such requests fall through to the catch-all and return the main menu with HTTP 200.
- `/mqtt`, `/wifi`, `/unit`, `/others` were registered without a method and therefore accept every method; a POST to them just renders the form.
- `/favicon.ico` and every other unknown URL return the main menu page.

### Response bodies

| Where | Content type | Body |
|---|---|---|
| `/cc`, changes applied | `application/json` | `{"msg": "Settings applied."}` |
| `/cc`, nothing differed | `application/json` | `{"msg": "No settings changed."}` |
| every `/save*` | `application/json` | `{"msg": "Settings saved, restarting."}` |
| `/reset`, `/reboot` | `text/plain` (body is JSON) | `{"msg": "Rebooting..."}` |
| `/control` when HVAC not connected | `text/plain`, status 302 | `HVAC unit not connected...` with headers `Location: /status`, `Refresh: 3`, `Cache-Control: no-cache` |
| `/upgradeStart` after last chunk | `text/plain`, status 302 | `Please wait while the device reboots...` with `Location: /`, `Refresh: 30` |

HTML pages carry the header `Server: ESP Async Web Server for Mitsubishi HVAC`. JSON and redirect responses do not. The legacy browser code ignores every response body.

## Menu structure

All menus are button forms (GET navigation) except Reboot, Reset and Logout.

**Main menu (`/`)**, top to bottom:

| Item | Appears when | Target |
|---|---|---|
| Control | HVAC connected at the moment the page is rendered | `GET /control` |
| WebSerialLite Console | `DEBUG` build; label is hard-coded English; opens in a new tab | `GET /webserial` |
| Setup | always | `GET /setup` |
| Status | always | `GET /status` |
| Firmware Upgrade | always | `GET /upgrade` |
| Reboot (red) | always | `POST /reboot` via script, no confirm dialog |
| Logout (yellow link) | a login password is set | script link, see [Logout](#logout-link) |

**Setup menu (`/setup`)**: MQTT (`/mqtt`), WIFI (`/wifi`), Unit (`/unit`), Others (`/others`), Reset configuration (red, `POST /reset`, asks for confirmation), then a Back button (`history.back()`).

Sub-pages (`/mqtt`, `/wifi`, `/unit`, `/others`, `/upgrade`, `/control`, `/status`) end with a Back button that calls `history.back()`; there is no link to a fixed parent page.

## Pages and form fields

All forms submit through the script described in [Browser-side behaviour](#browser-side-behaviour) as `multipart/form-data` POST, except the upgrade form (native submit). Field prefill is the runtime value, not necessarily the stored file value.

### MQTT page `/mqtt` (form `mqtt`, action `/saveMqtt`)

| Field `name` | Label (English) | Input | Prefill | Notes |
|---|---|---|---|---|
| `fn` | Friendly name | text | `mqtt_fn` (defaults to hostname) | no validation |
| `mh` | Host | text | `mqtt_server` | no validation |
| `ml` | Port (default 1883) | invalid type `numeric` (acts as text), placeholder `1883` | `mqtt_port` | empty stored as `1883` |
| `mu` | User | text | `mqtt_username` | |
| `mp` | Password | password, **value pre-filled with the stored password** | `mqtt_password` | |
| `mt` | Topic | text | `mqtt_topic` (default `mitsubishi2mqtt`) | |

Button: Save & Reboot (green).

### Wi-Fi page `/wifi` (form `wifi`, action `/saveWifi`)

| Field `name` | Label | Input | Prefill | Notes |
|---|---|---|---|---|
| `hn` | Hostname | text | current hostname | not escaped; empty is accepted |
| `ssid` | SSID | text | stored SSID of the network to join | `'` replaced by `&apos;` |
| `psk` | PSK | **text** (visible) | stored password | `'` replaced by `&apos;` |

The captive-portal variant of this form (title "Initial setup") prefills only the hostname (current runtime value, which is the default `HVAC_<id>` after a failed connect) and leaves SSID and PSK empty.

### Unit page `/unit` (form `unit`, action `/saveUnit`)

| Field `name` | Label | Input / options | Prefill |
|---|---|---|---|
| `tu` | Temperature unit | select: `C` Celsius, `F` Fahrenheit | `use_fahrenheit` |
| `min` | Minimum temperature | number | stored limit converted to the current unit, truncated to int |
| `max` | Maximum temperature | number | same |
| `md` | Mode support | select: `all` "All modes", `nht` "All modes except heat" | `support_heat_mode` |
| `username` | Username | text | stored login username |
| `password` | Password | password, **value pre-filled with the stored password** | stored login password |

`min`/`max` are posted in the unit currently active at page load, not in the unit selected in `tu` (defect, see `issues.md`). Prefill examples: 16 and 31 in Celsius; 61 and 88 in Fahrenheit. The number inputs carry no `min`/`max`/`step` attributes.

### Others page `/others` (form `others`, action `/saveOthers`)

| Field `name` | Label (English) | Options / input | Prefill |
|---|---|---|---|
| `serial` | Send debug messages to serial | select `ON`, `OFF` | `debug_mode_serial` |
| `webserial` | Send debug messages to webserial | select `ON`, `OFF` | `debug_mode_webserial` |
| `packets` | Send HVAC debug packets to MQTT | select `ON`, `OFF` | `debug_mode_packets` |
| `mqtt` | Send debug log messages to MQTT | select `ON`, `OFF` | `debug_mode_mqtt` |
| `height` | Sea level of installation (in m) | text | `device_height` |

The page is shown in all builds. In non-`DEBUG` builds the `webserial` choice has no effect.

### Control page `/control`

Only shown in a useful state when the HVAC is connected; otherwise 302 to `/status` (not applied in `TESTING_WITHOUT_HVAC` builds, which use fixed fake values: ON, AUTO, 24.5, AUTO, SWING, SWING, room 25.0).

The page is one form (`control`, action `/cc`, always posts **all six fields**). Controls:

| Control | Field `name` | Value options (posted value: shown text) | Selected when |
|---|---|---|---|
| Setpoint with `-` and `+` buttons | `temp` | free text, integer expected, in the current unit | prefill = setpoint converted to current unit, rounded (`+0.5` then truncate) |
| Power | `power` | `ON`: ON, `OFF`: OFF | `ON` iff current is `ON`; anything else selects `OFF` |
| Mode | `mode` | `AUTO`: icon+AUTO, `DRY`: icon+DRY, `COOL`: icon+COOL, `FAN`: icon+FAN, `HEAT`: icon+HEAT | current mode equals value |
| Fan | `fan` | `AUTO`, `QUIET`, `1`, `2`, `3`, `4` shown as AUTO, QUIET, SPEED 1..4 | current fan equals value |
| Vane | `vane` | `AUTO`, `SWING`, `1`..`5` shown as AUTO, SWING, POSITION 1..5 | current vane equals value |
| Wide vane | `widevane` | `SWING`, `<<`, `<`, `\|`, `>`, `>>`, `<>` shown as SWING, then POSITION 1..6 in that order (the fourth value is a single vertical bar) | current wide vane equals value |

Option icons are unicode characters in the option text: mode AUTO U+267B, DRY U+1F4A7, COOL U+2744 U+FE0F, FAN U+2743, HEAT U+2600 U+FE0F; fan AUTO U+267B, QUIET `....`, speeds `...:`, `..::`, `.:::`, `::::`; vane AUTO U+267B, SWING U+269F, positions U+279F; wide vane SWING U+269F, positions `<<`, `<`, `|`, `>`, `>>`, `<>`.

Settings-dependent behaviour on this page:

| Setting | Effect |
|---|---|
| `support_heat_mode` = false (`md=nht`) | The `HEAT` option is rendered `disabled` and is never marked selected. If the unit is currently in HEAT the browser falls back to the first enabled option (AUTO) and the next submit sends `mode=AUTO` (defect). The server does not reject `mode=HEAT`; the restriction is UI-only. |
| `use_fahrenheit` = true | Room temperature and setpoint are converted (`F = round(1.8*C + 32)`) and labelled with the unit string; `/cc` converts `temp` back with `C = (F - 32) / 1.8`, **truncated** to an integer. The +/- script still clamps to the Celsius limits (defect). |
| `hp_min_temp` / `hp_max_temp` | Injected into the +/- script as the numbers `tMin`/`tMax` (always Celsius). `/cc` rejects a converted temperature outside the range. Defaults 16 and 31. |

The label above the +/- control reads "Current temperature (<room temp, 2 decimals> <unit>)": the label text is the room temperature while the input edits the setpoint. There is no separate "Temperature" label.

### Control submit semantics `/cc`

1. Reads current settings from the HVAC library.
2. Processes fields in this fixed order: power, mode, temp, fan, vane, widevane. A field is acted on only if present in the POST body (multipart or urlencoded form parameter; query-string parameters are ignored).
3. For each present field it compares the string with the current value and, if different, calls the corresponding HVAC setter and sets "changed".
4. Temperature: `temp` is converted to Celsius, truncated to an integer and stored in an **8-bit unsigned** variable, so values wrap modulo 256 (`temp=272` is accepted as 16; a negative or non-numeric value ends up outside the range). If it is outside [`hp_min_temp`, `hp_max_temp`] the handler logs and **returns without sending any response** (the client hangs until the connection is closed after about 3 s). Power and mode have already been staged by then; fan, vane, wide vane are skipped. Otherwise it is compared with the **truncated** current setpoint and applied as an integer.
5. No whitelist validation of power, mode, fan, vane, widevane values. The HVAC library maps an unknown string to the first entry of its table: power `OFF`, mode `HEAT`, fan `AUTO`, vane `AUTO`, wide vane `<<`. The handler still reports "Settings applied.".
6. If anything changed it triggers the MQTT settings publish and answers `Settings applied.`; otherwise `No settings changed.`. The setters only stage the wanted values: the HVAC library sends them to the unit on a later `hp.sync()` in `loop()`, so the reply (and the MQTT publish, which carries the library's **current**, not yet updated settings) precede the actual change.
7. `/cc` does not check that the HVAC is connected.

### Status page `/status`

No script, no menu wrapper, ends with a Back button. Rows:

| Row | Content |
|---|---|
| Title | "Status" |
| HVAC status | CONNECTED (green `#47c266`) or DISCONNECTED (red `#d43535`) |
| HVAC connection every | `60s` (the HVAC retry interval, `HP_RETRY_INTERVAL_MS / 1000`) |
| MQTT status | CONNECTED/DISCONNECTED coloured, followed by the PubSubClient state number in parentheses (`-4` timeout, `-3` connection lost, `-2` connect failed, `-1` disconnected, `0` connected, `1`..`5` protocol/id/unavailable/bad credentials/unauthorized) |
| WIFI RSSI | `WiFi.RSSI()` followed by `dBm` |

Environment block (build has `M5STACK_ENV_UNIT`; always shown, zeros if a sensor is absent):

| Row | Value |
|---|---|
| Humidity | 2 decimals + ` rH` |
| Temperature | 2 decimals + `°F` or `°C` (value already converted at sampling time) |
| Pressure | `env_pressure / 100`, 2 decimals, ` hPa` |
| Pressure (@ `<height>`m) | expected standard-atmosphere pressure at the configured height, `/ 100`, 2 decimals, ` hPa`; uses the same label text as the row above |
| Altitude | 2 decimals + ` m` (sensor library value) |

The coloured status markup contains an unclosed `<span>` (HTML defect, only in the CONNECTED variant). IP address, MAC and firmware version are not shown; the hostname appears only in the page title and heading, and the build date in the footer is the only version information.

### Upgrade page `/upgrade`

Fieldset "Firmware Upgrade" with the text "Please select a .bin-file.", a file input (`name=upload`, `accept=.bin`, client-side hint only) and a green "Start upgrade" submit button. The form is a **native** multipart POST to `/upgradeStart`. The button's click handler only shows the spinner. See [Firmware upgrade flow](#firmware-upgrade-flow).

### Main menu and Setup pages

No fields. The Setup page also contains the reset form (`reset`, hidden inputs `url` = `/` and `confirm` = the confirmation text).

## Browser-side behaviour

Two inline `<script>` blocks, no external libraries: `js_submit` (functions `doShowSpinner`, `doSubmit`; present on every page except Status) and `js_temperature_buttons` (functions `setTemp`, `cc`; Control page only), plus inline `onClick`/`onChange` attributes and the `javascript:` logout link. The browser must support `fetch`, `async` functions, `FormData` and `form.requestSubmit()`.

### Submit flow (`doSubmit(formId, showSpinner = true)`)

Used by Reboot, Reset and every Save button, and (without spinner) by the control form.

1. Look up the form by id; if missing, log to console and stop.
2. Install an `onsubmit` handler on the form. That handler cancels the native submit, then `fetch`es the form's `action` with method **POST** (forced, even for forms declared without method) and body `FormData(form)` (multipart).
3. After the request is started: if `showSpinner`, call `doShowSpinner()`: hide element `#menu`, show element `#spinner` ("Please wait...").
4. When the response arrives and `response.ok`: if an element with id `url` exists, wait `REBOOT_TIMEOUT_S` (3 s) and set `window.location.href` to that element's value (`/` everywhere). No other response handling. A not-ok response is ignored silently and a network error is only logged to the console; in both cases the spinner stays and nothing else happens.
5. Back in `doSubmit`: if an element with id `confirm` exists, show `confirm()` with its value; on Cancel return without submitting. Otherwise call `form.requestSubmit()`.

Which forms carry a `url` element (redirect after success): reboot, reset, mqtt, wifi (also the captive form), unit, others. The control form has none, so it never redirects and never shows the spinner. Only the reset form carries `confirm`.

Quirks to be aware of (all in `issues.md`): the green Save buttons are default-type buttons inside the form, so the click both calls `requestSubmit()` and performs a native submit, which likely sends the POST twice (not verified in a browser); the captive page has no `#menu`, so `doShowSpinner()` throws after the POST has been sent; the redirect happens only if the response was received, but the device restarts immediately after sending it.

### Temperature buttons

`setTemp(add)`: reads `parseInt(#temp.value) + add`. Below `tMin` the field is set to `tMin`; above `tMax` it is set to `tMax` (neither submits). Otherwise, if the value changed, it writes the value and calls `doSubmit('control', false)`. The field's `onChange` calls `setTemp(0)`, which can only clamp; **a typed temperature is not submitted by itself**, it is posted with the next select change or +/- press. `tMin`/`tMax` are the Celsius limits even in Fahrenheit mode.

### Auto-submit

Each of the five selects on the control page (`power`, `mode`, `fan`, `vane`, `widevane`) calls `doSubmit('control', false)` on change: the whole form is posted immediately, no button, no feedback, JSON response ignored.

### Confirm dialog

Only "Reset configuration": native `confirm()` with the language text "Do you really want to reset this unit?". There is no confirmation for Reboot, Save or firmware upload.

### Logout link

A `javascript:` link rewrites the current URL to contain the credentials `log:out@` and navigates to it. That makes the browser send wrong credentials, which is the only way the legacy UI "logs out". Shown only when a login password is set.

### Other

`<noscript>` shows "JavaScript required!" (hard-coded English). Back buttons call `history.back()`. There is no polling and no live update; every value is rendered once per request.

## Captive portal behaviour

Only exists when the device boots into AP mode (no Wi-Fi configured, or the connect failed). Details of AP, DNS and timers are in `networking.md`.

- Registered handlers, in order: `POST /saveWifi` (normal handler, calls `checkLogin`), then a catch-all handler restricted by the AP filter, then (DEBUG) the WebSerial routes, which are therefore shadowed for clients on the AP.
- The AP filter passes a request when the local IP the client connected to differs from the station IP, i.e. any request arriving over the soft-AP.
- The catch-all answers **every** method and URL with the same 200 HTML page: title and heading = hostname, the Wi-Fi form with the legend "Initial setup", the Save & Reboot button, the footer. No menu, no Back button, no redirect (OS captive-portal probes get a 200 page instead of their expected response, which is what triggers the sign-in popup).
- Fields are the Wi-Fi fields (`hn`, `ssid`, `psk`); the form posts to `/saveWifi`, which stores them and reboots. The device then tries to join the network.
- The `/login`, `/setup` and all other pages do not exist in this mode; they return the portal page.

## Firmware upgrade flow

1. User opens `/upgrade` and picks a `.bin` file (client hint only).
2. Native `POST /upgradeStart`, multipart, one file part. The request is handled chunk by chunk in the upload callback; the request handler itself is empty.
3. First chunk (offset 0): log "Upgrade started"; target is chosen **by file name**: a name containing the substring `spiffs` (case-sensitive) writes the filesystem partition (`U_SPIFFS`), anything else writes the next OTA application partition. The size passed to the updater is the whole request's `Content-Length` (slightly larger than the file).
4. Every chunk is written to the updater. Failures of begin or write are only logged; the loop continues. `begin()` fails (and every later write returns 0) when the announced size exceeds the target partition, which happens for an image that nearly fills the slot because the size includes the multipart overhead. Every chunk (1460 bytes) also calls `checkLogin()`, which on missing credentials sends a new 401 response per chunk.
5. Last chunk: the handler first sends the 302 response (`Location: /`, `Refresh: 30`, plain-text body), then calls `Update.end(true)` (accept even if fewer bytes than announced). On success it logs and restarts immediately; on failure it only logs, so the browser has already been told to reload while the old firmware keeps running.
6. Checks performed: the first byte of an application image must be `0xE9` (checked on the first buffer and again at the end); activating the new partition makes ESP-IDF validate the image structure and checksum. Filesystem images are not checked at all. There is no application-level signature, version or compatibility check, and `setMD5` is not used.

A POST without a file part never produces a response. An upload interrupted before the last chunk leaves the updater in the "running" state; the arduino-esp32 `begin()` then refuses every later upload ("already running") until the next reboot.

## Reset and reboot semantics

| Action | Trigger | What happens | After |
|---|---|---|---|
| Reboot | `POST /reboot` (any method works) | answers `Rebooting...`, then `ESP.restart()` immediately | boots with stored settings; the browser redirects to `/` after 3 s, usually before the device is up |
| Reset configuration | `POST /reset` (any method works), asked via confirm dialog in the UI | formats the SPIFFS partition (removes all four JSON files; takes seconds, runs inside the web server task), answers `Rebooting...`, restarts | no Wi-Fi config: boots into AP/captive mode with default hostname, MQTT unconfigured, all defaults. Firmware is untouched. Wi-Fi credentials kept by the arduino-esp32 driver in NVS are likely **not** erased. |
| Save settings | `POST /save*` | writes one JSON file, answers `Settings saved, restarting.`, restarts immediately | new values take effect only after the restart; nothing is applied live |

No other action restarts the device from the web UI. Restarts also come from the Wi-Fi loss policy and an MQTT `reboot` message (see `networking.md`).

## Authentication as implemented

Short version, full trace in `networking.md`.

- Enabled only if `login_password` is non-empty (username alone does nothing).
- `checkLogin()` sends a 401 digest challenge on failed or missing credentials **and then returns true**, so the calling handler continues and sends its normal response, with all side effects, on the same connection.
- `/reset`, `/reboot`, the captive portal and the WebSerial routes never check credentials. `/upgradeStart` ignores the result.
- Effect for a normal browser: it shows the first (401) response and prompts, so the UI seems protected. Any client that does not stop at the first response, or that only cares about side effects, bypasses it completely.

## HTML escaping

None is done, except in one place.

| Value | Where inserted | Escaped? |
|---|---|---|
| hostname | `<title>` and `<h3>` on every page; Wi-Fi form value | No |
| MQTT friendly name, host, port, user, password, topic | single-quoted `value` attributes | No |
| login username, login password | single-quoted `value` attributes | No |
| Wi-Fi SSID, PSK | single-quoted `value` attributes | Only `'` becomes `&apos;`; `& < > "` untouched, so a stored entity-like value such as `&amp;` is decoded by the browser when the form is rendered and the next save of that form stores `&` |
| numbers (limits, height, status values) | text | n/a (formatted by the firmware) |
| language strings | text | Static |

Values are passed to `printf` as arguments, so `%` in user data is safe.

## Visual design

Dark theme: page background `#252525`, text `#eaeaea`, fieldsets `#4f4f4f`, Verdana/sans-serif. One centred column of fixed width 340 px (`.main`, left-aligned content inside a centred body), viewport meta `width=device-width, initial-scale=1`. Full-width blue buttons (`#1fa3ec`, hover `#0e70a4`, 2.4 rem line height, rounded 0.3 rem); modifiers: green save/+/- (`#47c266`), red destructive (`#d43535`, hover `#931f1f`), yellow logout link (black text on `#ff0`). Selects 40 px high on light grey (`#ddd`) with black text. Spinner: 64 px ring in `#1fa3ec`, 0.8 s linear rotation. Footer: 10 px grey right-aligned text after a rule, `E4M build <signature>`. Everything is inline; there are no images, fonts or external requests.

## UI text inventory by page

Translations are dropped in the rewrite; English (`languages/en-GB.h`) is the reference. 102 keys exist per language, 79 are used.

| Page | Texts used (English) |
|---|---|
| Main menu | Control, Setup, Status, Firmware Upgrade, Reboot, Logout; hard-coded: WebSerialLite Console |
| Setup menu | MQTT, WIFI, Unit, Others, Reset configuration, "Do you really want to reset this unit?", Back |
| Shared buttons/choices | Back, "Save & Reboot", "Start upgrade", ON, OFF, AUTO, HEAT, DRY, COOL, FAN, QUIET, SPEED, SWING, POSITION, Celsius, Fahrenheit, "All modes", "All modes except heat", "Please wait..." |
| MQTT | "MQTT Parameters", "Friendly name", Host, "Port (default 1883)", User, Password, Topic |
| Wi-Fi / captive | "WIFI Parameters", Hostname, SSID, PSK; captive title "Initial setup" |
| Unit | "Unit configuration", "Temperature unit", "Minimum temperature", "Maximum temperature", "Mode support", Username, Password |
| Others | "Others Parameters", the four "Send ..." debug labels, "Sea level of installation (in m)" |
| Status | Status, "HVAC status", "HVAC connection every", "MQTT status", "WIFI RSSI", CONNECTED, DISCONNECTED, Environment, Humidity, Temperature, Pressure, Altitude, `°C`, `°F` |
| Control | "Control Unit", Power, Mode, Fan, Vane, "Wide Vane", "Current temperature" |
| Upgrade | "Firmware Upgrade", "Please select a .bin-file." |

Hard-coded English outside the language files: "JavaScript required!", "WebSerialLite Console", "E4M build", "Please wait while the device reboots...", "HVAC unit not connected...", all JSON `msg` texts, unit suffixes `rH`, `hPa`, `dBm`, `m`, `s`.

Dead language keys (defined, never referenced): `txt_ctrl_temp`, `txt_init_reboot`, `txt_init_reboot_mes`, `txt_login`, `txt_login_failure`, `txt_login_success`, `txt_login_title`, `txt_others_haauto`, `txt_others_hatopic`, `txt_unit_steptemp`, `txt_upgrade_start`, `txt_upload_aborted`, `txt_upload_buffer`, `txt_upload_code`, `txt_upload_error`, `txt_upload_failed`, `txt_upload_fileheader`, `txt_upload_filetoolarge`, `txt_upload_flashsize`, `txt_upload_nofile`, `txt_upload_refresh`, `txt_upload_sucess`, `txt_wifi_otap` (23 keys). They hint at features that were planned or inherited and never built: login page, Home Assistant autodiscovery, temperature step, OTA password, detailed upload errors.

## Open questions

- Does the double POST on Save really occur in current browsers? Derived from reading `requestSubmit()` plus a default-type submit button; not tested.
- What does a raw client receive after the 401 on a failed `checkLogin()`? Derived from the library source (second `send()` on an already answered request); not tested on hardware.
- Which arduino-esp32 core version produced the last build is not recorded (M5Stack core 3.2.2 and esp32 3.3.0 are installed locally); core-dependent statements above cite those sources.
- The `Refresh` header on 302 responses is ignored by browsers that follow the redirect; the intended "wait then reload" UX was never reliably achieved.
