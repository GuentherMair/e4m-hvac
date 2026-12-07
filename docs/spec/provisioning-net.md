# Target design: networking, provisioning, button, LED

## Net state machine (`net/core`, pure, driven by events + a clock)
```
BOOT -> (no creds)        -> SETUP_AP            (AP only, setup mode on)
BOOT -> (creds)           -> STA_CONNECTING
STA_CONNECTING -> got IP  -> STA_UP
STA_CONNECTING -> fail    -> backoff -> STA_CONNECTING
STA_UP -> link lost       -> STA_CONNECTING (immediate, then backoff)
STA_CONNECTING for > 5 min since boot/last up -> APSTA (setup AP in addition,
                                                  keeps retrying STA)
any state + UI_BTN_SETUP  -> SETUP_AP (STA kept if creds exist -> APSTA)
setup window expiry / STA_UP after setup -> AP off (stays while unclaimed,
                                            without creds, escalated, or a
                                            save waits for its result)
```
Unclaimed (no admin record): the AP is up in every state, and BOOT opens the
10 min setup window.
- Backoff: 1, 2, 4, 8, 16, 30 s, then 30 s steady, jitter +-20 %. Reset on
  `STA_UP`. **Never reboot because Wi-Fi is down** (legacy rebooted every 5 min).
- Wrong password / auth failure is reported distinctly from "SSID not found".
- Wi-Fi power save: `WIFI_PS_MIN_MODEM` for latency/power balance; configurable
  build flag.
- Hostname: user-set or `hvac-<last 6 hex of MAC>`; valid DNS label
  (`[a-z0-9-]`, 1-32 chars), validated on save. Used for DHCP name and mDNS.
- mDNS: `<hostname>.local`, service `_http._tcp` port 80. Starts on `NET_STA_UP`.
- Scan: `GET /api/wifi/scan` runs an async scan (setup mode only, <= 1 per
  5 s), returns up to 20 entries {ssid, rssi, secure}, sorted by RSSI,
  duplicates collapsed.

## Setup AP
- SSID `HVAC-<last 6 hex MAC>`, WPA2-PSK, channel 1 (fixed by the net glue; "auto" is not implemented), 192.168.4.1/24, DHCP on.
- Wildcard DNS (answers every A query with 192.168.4.1) + HTTP redirect of
  unknown paths to `/` so phones show the captive-portal sheet. Captive
  detection URLs (Android `generate_204`, Apple `hotspot-detect.html`,
  Windows `connecttest.txt`) answer so the OS opens the portal.
- Setup UI (same SPA, `setup` view): Wi-Fi (scan list + password), device name,
  admin password (first boot). Saving applies without a full reboot where
  possible; otherwise the device restarts itself after replying.
- Unclaimed device and no window for this visitor (closed, or station side):
  instead of a login form the SPA shows "Hold button for 3 s / then use setup
  Wi-Fi", asks `/api/hello` every 3 s and switches to the setup view.

## Button (GPIO41, active low) - `ui_button/core`
Input: `(level, now_us)` samples/edges. Output: events. Pure state machine.
| Gesture | Result |
|---|---|
| press < 50 ms | ignored (debounce 30 ms) |
| hold >= 3 s | `UI_BTN_SETUP` fires **at the 3 s mark** (LED confirms): setup window, and clears login lockouts and the setup rate limit |
| hold >= 10 s | `UI_BTN_RESET` fires at 10 s; the 3 s action is not undone but superseded by factory reset |
| release | no extra event |
Factory reset erases NVS (settings, credentials, hashes), then reboots into
first-boot setup mode. The web "factory reset" button requires a session and
the same code path.

## LED (single WS2812, GPIO35) - `status_led/core`
Pure map `State -> {color, pattern}`; glue renders patterns on a timer.
Priority high -> low:
| Priority | State | Pattern |
|---|---|---|
| 1 | OTA in progress | white fast blink |
| 2 | Factory reset armed (10 s) | red solid |
| 3 | Setup mode active | blue slow pulse |
| 4 | Wi-Fi connecting | amber blink |
| 5 | Wi-Fi up, HVAC link down | cyan dim solid |
| 6 | Everything up | green dim solid for 3 s after change, then off |
| 7 | Error (Wi-Fi auth failure, sensor/HVAC fault latched) | red double-blink |
Brightness capped (<= 20 %); LED can be disabled in device settings.
Exact colours/timings are constants in one table, unit-tested.

## Boot order (all non-blocking)
Implemented in `main/main.cpp`; the order is part of the design.
1. `logbus` (hooks `esp_log`), event bus, default event loop.
2. NVS init (erased only when it holds no `e4m` data, see `security.md`) +
   settings load (defaults on corrupt/missing), then `ota`
   (detects a pending-verify image; before net), `system`, status LED, button.
3. `hvac` and `sensors` (no network needed; their config callbacks take the
   settings lock and copy values out).
4. `api` (web server), `mqtt_bridge`.
5. `net` LAST: its first events (AP up, setup mode) go out within
   milliseconds and every subscriber must already exist.
6. `SYS_BOOT_DONE`; the OTA confirm policy runs from there (`ota::set_http_serving`
   was set once httpd served).
HVAC and sensors must work with no network at all.

## Clarifications from the net core
- **Escalation AP** (STA failing for 5 min with credentials stored): the AP
  comes up, but **setup mode stays off**, so the unauthenticated setup routes
  remain closed. The owner joins the AP, logs in with the admin password and
  edits `net` via `PUT /api/config/net`. Only a missing admin password (first
  boot) or the button opens setup mode.
- Setup mode is on only inside a 10 min window: opened at boot when there is no
  admin record, or by the button (which restarts the 10 min).
  `expires_at_us` is its end, 0 exactly when inactive.
- The AP is up while setup mode is on, while there is no admin record, without
  credentials, during escalation, or while a setup save waits for its result.
  Losing the record at runtime raises the AP but opens no window.
- After a setup save and `STA_UP`, the window ends 15 s later so the UI can show
  the result, then the AP closes. A save never extends the window.
- A save made shortly before the window's end keeps the AP (setup routes closed)
  while its first connect attempt is pending, and 15 s past `STA_UP`. When that
  attempt fails (wrong password, no AP, 20 s without an IP) the hold ends, even
  if a later retry would succeed; escalation or the button bring the AP back.
- Connect attempts time out after 20 s (never wait for an IP indefinitely).
- The glue must drop disconnect events caused by its own `stop_sta()`.
- **Unusable admin record**: `NetConfig.auth_fault` (the stored record failed
  to load: bad CRC or payload, newer schema, NVS that does not open) makes the
  state machine treat the password as set. Setup mode then comes only from the
  button (a power-on window still open ends); the AP runs when there are no
  credentials, but the unauthenticated routes stay closed.
  `INetControl::auth_fault()` feeds
  `hello.auth_fault`. A setup save that stores a new admin record clears it.
- The captive DNS binds to 192.168.4.1, not to every address.
- Dropped actor messages (full queue) are counted by the bus handlers and the
  Wi-Fi event callbacks and logged from the net task: those callbacks have
  about 1.2 KB of stack left.
- API must JSON-escape SSIDs (the core only drops non-UTF-8/control SSIDs).
