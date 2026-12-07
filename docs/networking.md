# Legacy networking, boot sequence and authentication

How the old firmware connects to Wi-Fi, falls back to an access point with a captive portal, boots its subsystems, restarts itself, updates itself over HTTP and authenticates web requests. The authentication is the most important thing to read: **it never rejects a request**, and the challenge it sends is Digest, not Basic.

Sources: `esp4mitsubishi.ino` (`setup()`/`loop()`), `7_wifi.ino`, `3_led.ino`, `0_helpers.ino`, `5_webinterface.ino`, `config.h`; library behaviour from ESPAsyncWebServer 3.2.4, WebSerialLite 2.3.0 and the arduino-esp32 core sources installed locally (M5Stack core 3.2.2, esp32 core 3.3.0; the core used for the last build is not recorded). Companion files: `web-interface-legacy.md`, `settings-storage.md`, `issues.md`.

## Timings and constants

| Constant | Value | Used for |
|---|---|---|
| `WIFI_TIMEOUT_MS` | 12 s | station connect attempt at boot |
| `WIFI_RETRY_INTERVAL_MS` | 5 min | AP lifetime before a retry reboot; Wi-Fi-loss grace before reboot |
| `MQTT_RETRY_INTERVAL_MS` | 1 s | wait between MQTT connect rounds |
| `MQTT_STATUS_UPDATE_INTERVAL_MS` | 30 s | throttle for HVAC status publishes |
| `MQTT_ENVUNIT_REFRESH_MS` / `ENVUNIT_REFRESH_MS` | 30 s / 5 s | environment publish / sample interval |
| `HP_RETRY_INTERVAL_MS` | 60 s | HVAC connection retry (also shown on the status page) |
| `REBOOT_TIMEOUT_S` | `"3"` | browser redirect delay after a save/reboot response |
| `DNS_PORT` | 53 | captive-portal DNS |
| `ACCESS_POINT_IP` / netmask | 192.168.1.1 / 255.255.255.0 | soft-AP |
| `HOSTNAME_PREFIX` | `HVAC_` | default hostname |

## Boot sequence in `setup()`

1. Start USB serial at 115200 baud, print a banner (when `DEBUG`).
2. Initialise the environment sensors (I2C SDA 38, SCL 39, 400 kHz): SHT4x at 0x44 (high precision, heater off) and BMP280 (normal mode, temperature x2, pressure x16, filter x16, standby 500 ms). A missing sensor is only logged; its values stay 0.
3. Initialise the status LED (NeoPixel on GPIO 35, one LED) and set it **blue**.
4. Set the default hostname `HVAC_<id>`.
5. Mount SPIFFS; if mounting fails, format it (it is not mounted again during this boot).
6. Load `wifi.json`, `mqtt.json`, `unit.json`, `others.json` (in that order). `wifi.json` may replace the hostname; `mqtt.json` defaults the friendly name to the hostname.
7. Hand the hostname to the Wi-Fi stack.
8. Build the footer signature.
9. Run `initWifi()`:
   - **Failure (portal mode):** set `captive_portal_active`, start the wildcard DNS server, register the portal routes, start the web server, **return from `setup()`**. MQTT and HVAC are never started in this mode.
   - **Success:** register the normal routes and start the web server, then start MQTT if `mqtt.json` existed (initial connect is blocking), then initialise the HVAC.
10. HVAC init: register settings/status/packet callbacks, enable external-update mode, open the HVAC serial port (Serial0 at the configured bit rate on RX pin 2, TX pin 1 for the Atom S3) and publish initial settings/status over MQTT.

The web server is already answering requests while MQTT and HVAC initialisation are still running; during that window the HVAC reports "not connected". On boards other than the Atom S3, serial debug logging is switched off at HVAC init because the serial port is shared.

## `loop()` duties, in order, every iteration

1. Sample environment sensors if 5 s elapsed; publish the environment JSON over MQTT every 30 s (even when MQTT is not connected or not configured, and also in portal mode).
2. Rebuild the footer signature if more than 1 s elapsed.
3. Wi-Fi policy: if in station mode and connected, push the deadline `wifi_timeout` to now + 5 min. Otherwise, if a Wi-Fi config file exists and the deadline passed, **restart**.
4. If in portal mode: service DNS (a no-op on cores with the async DNS server) and return; nothing below runs.
5. HVAC: if connected call `hp.sync()` every iteration; otherwise log and call `hp.sync()` at most every 60 s.
6. MQTT, if configured: state below "connected" (network errors) reconnects after 1 s (or immediately the first time); a reconnect round is blocking and makes up to 6 `connect()` calls 10 ms apart, each possibly waiting for PubSubClient's 15 s timeout; state above "connected" (broker refused: bad protocol, id, credentials, authorisation) makes `loop()` return early, so it stops retrying until reboot; when connected it publishes status (throttled to 30 s) and runs the MQTT client.

There is no watchdog handling, no OTA handler, no mDNS service and no NTP; the web server runs in its own task and calls into the same HVAC object as `loop()` without locking.

## Hostname handling

| Case | Hostname |
|---|---|
| No `wifi.json` | `HVAC_` + hex of the chip id |
| `wifi.json` has `hostname` | that string, even if empty |
| Station connect failed | reset to the default `HVAC_<id>` (the file is untouched) |

`<id>` = lowercase hex, no zero padding, of the 24 bits obtained from `ESP.getEfuseMac() >> 24`. The efuse MAC is stored with its first byte in the lowest position, so the result is the last three MAC bytes in reverse order, as one number: MAC `AA:BB:CC:11:22:33` gives `332211`. The result has up to 6 hex digits (leading zeros are dropped).

The hostname is used as: DHCP/station hostname, soft-AP SSID, MQTT client id, default MQTT friendly name, `<title>` and heading on every page. There is no validation of length or characters.

## Station connect flow (`connectWifi`)

1. Set the hostname; switch to station mode if needed and wait 10 ms.
2. Clear any static IP configuration (DHCP is forced).
3. `WiFi.begin(ssid, psk)`; deadline = now + 12 s.
4. Busy-wait until connected or the deadline passes. Each iteration logs the status text (idle, no SSID available, scan completed, connect failed, connection lost, disconnected) and flashes the LED (red 250 ms, off 250 ms). A wrong password or a missing network both simply run out the 12 s.
5. Not connected: log, LED solid red, return false (caller falls back to the access point, see below).
6. Connected: wait for an IP address with `delay(500)` per iteration. **This loop has no timeout and no check that the link is still up**; the check after it is unreachable.
7. Log the IP, LED off, return true.

Reconnects after a later link loss are done by the Wi-Fi driver's auto-reconnect; the firmware has no event handlers and only observes `WiFi.status()` in `loop()`. Static IP, multiple networks, hidden SSID handling, power-save and TX-power settings are not configured (driver defaults apply).

### LED feedback

| LED | Meaning |
|---|---|
| Blue | powered, booting; stays blue in portal mode when no SSID was configured (no connect attempt happens) |
| Red 250 ms on / 250 ms off | station connect in progress (up to 12 s) |
| Solid red | connect failed, portal mode active |
| Off | station connected |

Nothing else (HVAC, MQTT, upgrade) is signalled on the LED.

## Access point and captive portal fallback

Entered when `ap_ssid` is empty (no station attempt) or the 12 s connect failed.

| Aspect | Behaviour |
|---|---|
| Mode | access point only; no station |
| SSID | the current hostname (the default `HVAC_<id>` after a failed connect, the saved hostname if no SSID was configured). If that hostname is empty (saved empty, no SSID configured) the core refuses the AP (`SSID missing`, `AP.cpp:212-215`), the return value is not checked and no AP appears, while `captive_portal_active` is still set |
| Password | `login_password` if non-empty, else **open**. WPA2 needs 8 to 63 characters; with a 1 to 7 character password the core refuses to configure the AP and the return value is not checked, so no usable AP appears |
| Address | 192.168.1.1, gateway 192.168.1.1, netmask 255.255.255.0 |
| DHCP | core default lease range (192.168.1.2 to 192.168.1.12 in arduino-esp32 3.3.0, `NetworkInterface.cpp`). With the three-argument `softAPConfig` the core does not enable the DHCP DNS option in the sources inspected, so whether clients learn the DNS address from DHCP is unverified |
| Channel, clients, hidden | core defaults: channel 1, up to 4 clients, SSID visible |
| DNS | wildcard `*`: every A or ANY query answered with 192.168.1.1 (TTL 60 s); other record types get an empty answer; messages with several questions get an error code |
| HTTP | every URL answered by the Wi-Fi form page (see `web-interface-legacy.md`); only `POST /saveWifi` does real work |
| Lifetime | the AP deadline is now + 5 min; if a Wi-Fi config file exists the device restarts when it expires (retries the station connect). Without a config file it stays up indefinitely. The restart happens even while someone is filling in the form |

Other facts: `WiFi.persistent(false)` is called only in the AP branch and after the driver was already initialised, so station credentials are likely stored in NVS by the driver in addition to `wifi.json`.

## Wi-Fi loss policy

| Situation | What `loop()` does |
|---|---|
| Station connected | deadline pushed to now + 5 min on every iteration |
| Link lost (driver auto-reconnect running) | nothing while the deadline has not passed; once 5 min have passed since the last iteration that saw the link up and the link is still down: restart |
| AP mode, `wifi.json` exists | restart 5 min after AP start |
| AP mode, no `wifi.json` | never restarts |
| Boot before first `loop()` | `connectWifi` set the deadline to now + 12 s; the first connected iteration overrides it |

A restart re-runs the whole boot, including the 12 s connect attempt. `has_wifi_config` means "file exists", not "SSID is set", so an empty config also causes the 5-minute restart cycle. Timer comparisons use plain `millis() > deadline` on a 32-bit counter; see `issues.md` for the wraparound effect (every 49.7 days).

## Restart paths

Every restart is `restart(0)` (`ESP.restart()`, no delay, no graceful shutdown). There is no other reset source in the firmware.

| Trigger | Where |
|---|---|
| `POST /saveMqtt`, `/saveWifi`, `/saveUnit`, `/saveOthers`, right after the 200 reply | `5_webinterface.ino:244, 295, 355, 414` |
| `/reboot`, `/reset` (after the format), any HTTP method, no authentication | `5_webinterface.ino:147, 152` |
| End of a successful firmware or filesystem upload | `5_webinterface.ino:514` |
| Wi-Fi policy: 5 minutes without a station link, or 5 minutes in AP mode with a `wifi.json` | `esp4mitsubishi.ino:197` |
| MQTT message on `<topic>/<fn>/set` whose JSON has a `reboot` key (any value) | `6_mqtt.ino:85-87` |

## mDNS

Not started. The header for mDNS is included but `MDNS.begin()` is never called, so the device is reachable by name only if the router registers the DHCP hostname. There is no service advertisement.

## Firmware update mechanics

HTTP push only: browser uploads a `.bin` to `POST /upgradeStart`. No `ArduinoOTA`, no pull from a server, no version check, no rollback logic, no partition-table awareness beyond what the updater does (next OTA slot, or the SPIFFS partition when the uploaded file name contains `spiffs`). Flow, checks and failure behaviour are listed in `web-interface-legacy.md` under "Firmware upgrade flow". Facts specific to the update mechanism:

- Size given to the updater = full request `Content-Length` (file plus multipart overhead); the end call tolerates fewer bytes.
- A 302 reply is queued **before** the final commit; on success the device restarts immediately afterwards (the browser may never see the reply); on failure nothing visible happens.
- An interrupted upload leaves the updater locked ("already running") until reboot.
- Settings survive an application update; a `spiffs`-named image replaces them.

## Authentication model

One shared account: `login_username` + `login_password` from `unit.json` (plaintext, see `settings-storage.md`). No roles, no sessions, no cookies, no CSRF token, plain HTTP.

### Rules

- Authentication is **enabled only if `login_password` is non-empty**. A username with an empty password does nothing.
- The check runs per request via `checkLogin()` at the top of most handlers. It calls `request->authenticate(username, password)` and, on failure, `request->requestAuthentication()` with library defaults.
- `authenticate()` accepts an `Authorization` header of either scheme: **Basic** (base64 of `user:password`, compared to the stored pair) or **Digest** (MD5, checked against the stored plaintext password).
- `requestAuthentication()` defaults to a **Digest** challenge: `WWW-Authenticate: Digest realm="asyncesp", qop="auth", nonce="<md5 of rand()>", opaque="<md5 of rand()>"`. A Basic challenge (`realm="Login Required"`) is never sent by this firmware.
- Digest verification takes the nonce, URI, nc and cnonce from the client's header without checking them against anything the server issued (no nonce store, no URI comparison, no counter). A captured `Authorization` header can be replayed.

### Exact sequence on a failed or missing login

For a protected handler (every route except those in the next table), request without or with wrong credentials, password set:

1. The handler runs `checkLogin()`.
2. Because the `Authorization` header is empty or wrong, the firmware logs `Unauthenticated user!` (DEBUG builds only) and builds a 401 response with the Digest challenge and `Connection: close`, then sends it. It is written to the TCP socket immediately.
3. `checkLogin()` **returns true** regardless. The handler carries on: for a page it renders the full HTML and sends it as a second response on the same socket (replacing, and leaking, the first response object); for a save handler it **writes the settings file, answers 200 and restarts**.
4. A browser parses only the first (401, length 0) response, shows its login dialog and repeats the request with credentials. That is why the legacy UI appears to be protected.
5. A client that ignores the 401 (a raw socket, or any script that only needs the side effect) gets the page content and/or the side effect with no credentials.

For `/login` the same happens with a 302 to `/` as the second response.

### Which routes check what

| Route group | Auth behaviour |
|---|---|
| `/`, catch-all, `/control`, `/cc`, `/setup`, `/mqtt`, `/wifi`, `/unit`, `/others`, `/status`, `/upgrade`, `/save*` | `checkLogin()` (never blocks, sequence above) |
| `/upgradeStart` | `checkLogin()` called on every upload chunk, result ignored; no early exit |
| `/reset`, `/reboot` | **no check at all**, any HTTP method |
| `/login` | own check followed by a redirect regardless; not linked from any page |
| Captive-portal catch-all | no check (the AP password is the protection, or nothing if the AP is open) |
| `POST /saveWifi` in portal mode | `checkLogin()` as above |
| `/webserial`, `/webserialws` (DEBUG builds) | **no authentication**: WebSerialLite is started with empty credentials, which disables its own check. The websocket has no origin check |

The soft-AP password is the only layer that really enforces the login password, and only in portal mode.

## Footer signature and uptime string

Shown on every HTML page as `E4M build <signature>`.

Format: `<__DATE__> @ <__TIME__> (<prod|test>[/debug], up <uptime>)`, for example `Nov 30 2026 @ 17:38:00 (prod/debug, up 1h5m3s)`.

| Part | Source |
|---|---|
| Date and time | compiler `__DATE__` (`Mmm dd yyyy`, day space-padded) and `__TIME__` of the build; the only version information the firmware has |
| `prod` / `test` | `test` if `TESTING_WITHOUT_HVAC` is defined |
| `/debug` | appended if `DEBUG` is defined |
| `up ...` | built from `millis()`: days, hours and minutes are printed only when non-zero, seconds always, no separators or padding; examples: 0 s gives `up 0s`, 3600 s gives `up 1h0s`, 90061 s gives `up 1d1h1m1s` |

Computation: seconds = `millis()/1000`; minutes, hours and days are derived by subtracting the lower units. The subtraction mixes units (minutes subtracted from seconds), but the results are arithmetically correct for every value because the error is always smaller than the divisor. Recomputed in `loop()` when more than 1 s has passed since the last time, so a page shows a value up to 1 s old. The counter is the 32-bit `millis()`, so the displayed uptime restarts from zero after 49 d 17 h 2 m 47 s, and `signature` is a shared `String` rewritten by the main task while the web task reads it.

## Open questions

- Is the DHCP lease advertising a DNS server (option 6) on the soft-AP? Depends on the core version; determines whether the captive portal pops up automatically on phones.
- Do browsers receive the response to `/save*`, `/reboot`, `/reset` and `/upgradeStart` before the restart? It is a race (`restart(0)` right after `send`); behaviour on real hardware not recorded.
- Is the Wi-Fi driver's NVS credential store really populated (default persistence) and left behind by `/reset`? Needs a hardware check.
- Why does the Atom S3 build use an HVAC bit rate of 2048 (the Mitsubishi connector normally uses 2400 baud)? Outside this document's area; flagged for whoever documents the HVAC side.
- Behaviour of the first save after flashing a blank flash (SPIFFS unmounted after the format in `setup()`): see `settings-storage.md`.
