# Target design: security

Baseline for a LAN-only appliance. MQTT optionally uses TLS, HTTP does not. Every legacy defect in
`docs/issues.md` with security category gets a regression test or an explicit
"N/A by design" note in `docs/spec/testing.md`.

## Threat model
In scope: other devices on the same LAN/Wi-Fi, drive-by access to the setup AP,
malicious web pages the owner visits (CSRF), malformed MQTT/REST input,
malicious or corrupt firmware uploads.
Out of scope: network sniffing of HTTP (no TLS), physical attackers (button + USB are
full authority), compromised MQTT broker.

## Authentication
- Admin password is **mandatory**, set at first setup. No default password.
- Single admin account. The user name is the fixed text `admin`: shown in
  Setup > Device; the login form holds it as a read-only, visually hidden
  `username` field so password managers can store the pair.
- Password: min 8 chars, max 64. Stored as PBKDF2-HMAC-SHA256 (>= 10 000
  iterations, 16-byte random salt; a stored record above 100 000 iterations
  is rejected so a corrupt blob cannot trip the 10 s task watchdog) in NVS.
  Never stored or logged in clear. Verify in constant time.
- Login: `POST /api/login` -> random 128-bit session token in cookie
  `sid` (`HttpOnly; SameSite=Strict; Path=/`). Max 4 sessions in RAM (LRU),
  idle expiry 30 min, absolute expiry 12 h. Reboot invalidates all.
- The key derivation (login, password change, setup) runs on a copy of the
  record with the api mutex and the settings lock released, so a 100 000
  iteration record cannot stall the other tasks; password change and setup
  re-check the record (and the setup window) afterwards and answer 409/403
  instead of overwriting a concurrent change.
- Brute force: failed logins and wrong `current` passwords count per source
  address (8 slots; the least recently used one is reused, unlocked ones
  first). After 5, that source is locked for 5 s, doubling to a 300 s cap; its
  lock affects no other source.
- Backstop against address rotation: after 20 counted failures without any
  success, everyone is locked for 5 s, doubling to a 60 s cap. Only the first 5
  failures of a source count (again once it succeeds or its slot is reused), so
  one source alone never reaches it; four or more addresses do.
- A success clears that source and the global count. `Retry-After` is the
  longer of the two locks; the check happens before the request body is read.
- The counters are RAM only: a reboot or the 3 s button hold clears them (the
  hold also clears the setup rate limit).
- Each failed check is logged with source address and the lock it caused, never
  the password: at most one plain and one lock line per 5 s.
- **Every route except the allow-list requires a valid session.**
  Allow-list: static assets, `GET /api/hello`, `POST /api/login`, and the
  setup routes while `setup_mode` is active (below). One more, only while the
  owner switches `net.public_state` on: `GET`/`HEAD /api/state` from the
  station side (class `Read` in `auth::authorize`; default off; never the
  setup access point; the switch is read on every request).
- Implement authorization as ONE decision function (`auth::authorize(request
  descriptor) -> allow | deny(401/403)`) used by the router; handlers never
  check auth themselves. Test it table-driven for every route and method.

## CSRF
- Cookie `SameSite=Strict` plus a required custom header (`X-E4M: 1`) on every
  non-GET request; requests lacking it get 403. State changes are never GET.
- SSE (`GET /api/events`) is cookie-authenticated, read-only. It ends when its
  session dies and never keeps a session alive (`SessionTable::alive` does not
  touch the idle timer); logout, password change and a planned reboot close it.

## Setup mode (physical-presence authority)
- Setup mode exists **only inside a 10 min window**. The window opens at
  power-on when no admin password exists (first boot), or when the button is
  held 3 s. Only another press extends it; a setup save does not.
- A save still waiting for Wi-Fi keeps the setup **AP**, never the routes, past
  the window: until its first connect attempt gives up, or 15 s after STA up.
- While no admin password exists the setup AP stays up, also after the window
  closed and with Wi-Fi credentials stored, so the owner can reach the device;
  the UI then says to hold the button. A power cycle opens a new window.
- A stored admin record that cannot be loaded or used (bad CRC, bad payload,
  newer schema, NVS that does not open) counts as "set but unusable"
  (`hello.auth_fault`): no power-on window, setup mode opens ONLY through the
  button. A new password stored through that setup replaces the record.
- While active, `POST /api/setup` (Wi-Fi credentials, device name, and the
  admin password if none exists) and `GET /api/wifi/scan` are allowed without
  a session, **only from the SoftAP interface**.
- Rate limit: `POST /api/setup` takes 5 attempts per rolling 60 s (all sources
  together), further ones get 429 `locked` with `Retry-After`. What the router
  refuses (window closed, station side, no `X-E4M`) is not counted.
- Every setup attempt is logged with source address and outcome (`setup
  accepted from ...`, `setup refused: <code> [field] from ...`), never with a
  password or PSK. Refused lines: at most one per 5 s, so they cannot flush the
  log ring.
- Leaving setup mode closes those routes immediately.

## Secrets
- Wi-Fi PSK, MQTT password, admin hash, session tokens: write-only over the
  API. `GET` returns booleans (`psk_set`, `password_set`), never values.
- UI password inputs use `type=password` and are never prefilled. They carry
  `autocomplete` `current-password` / `new-password` on purpose, for password
  managers; the other inputs use `off`.
- `logbus` redaction masks values for keys matching
  `(pass|psk|secret|token|key)` as a second line of defence.
- MQTT debug topics never carry credentials.

## Input handling
- All external input (REST JSON, MQTT payloads, uploads, form fields) is
  length-bounded and validated against the schema before use. Unknown keys are
  ignored; invalid values are rejected with a stable error code, never passed
  on to the HVAC layer.
- Fixed maximum request body: 4 KB JSON (1536 B for login and setup), firmware
  upload limited to the OTA slot size. Payload buffers are never sized from
  untrusted length without a hard cap.
- Output encoding: the SPA builds the DOM with `textContent`/attributes, never
  `innerHTML` with device or user strings (kills the legacy XSS class).

## Persistent storage
NVS init never erases a partition that holds our `e4m` namespace. When NVS
reports `NO_FREE_PAGES` or `NEW_VERSION_FOUND`, the raw pages are scanned for
that namespace: absent (or blank) = erase and start fresh; present or unknown
= keep the data, log the error and fail the start: main restarts and, after
three unproven boots, comes up in safe mode (admin record only). Only a
factory reset or a flash erase destroys the data.

## Request budgets
Access is decided from method, path and headers before any body byte is read.
Header, body and reply time limits keep a LAN host from holding the single
httpd task: see `rest-api.md` "Time limits".

## OTA
- Authenticated `POST /api/ota` (raw binary, `Content-Length` required).
  The slot is erased sector by sector as the data arrives
  (`OTA_WITH_SEQUENTIAL_WRITES`): erasing the declared size up front would
  block the httpd task for seconds (about 20-40 ms per 4 KB sector).
- Reject early: image larger than slot, wrong magic (0xE9), wrong chip id,
  project name mismatch. Stream into the inactive slot; abort and keep the
  running image on ANY write/validate error (legacy kept writing).
- New image boots in "pending verify" state. It must call
  `esp_ota_mark_app_valid_cancel_rollback()` only after: Wi-Fi/AP up, HTTP
  server serving, and 60 s of stable operation (or setup mode reached). A
  crash or watchdog reset before that rolls back automatically.
- Optional signed images (secure boot) are out of scope; note as follow-up.

## Network exposure
- AP: WPA2-PSK, SSID `HVAC-<last 6 hex of MAC>`, password derived from the full
  MAC (documented in the README; deterrent, not a secret), 192.168.4.1/24,
  max 2 stations. Up during setup mode, while no admin password exists, without
  Wi-Fi credentials, after 5 min of failing STA and while a setup save waits for
  its result (`provisioning-net.md`).
- The captive DNS answers on the SoftAP address (192.168.4.1) only, never as a
  resolver on the STA side.
- No debug console without auth. No WebSerial equivalent without a session.
- mDNS advertises hostname and `_http._tcp` only (no model/serial details).

## Accepted residual risks
- **No TLS for HTTP**: passwords, session cookie and setup form travel in clear
  text. The MQTT password does too unless `mqtt.tls` is on; with it on, an
  unverifiable broker is refused, there is no switch to skip the check.
- **Open state read** (`net.public_state`, off by default): while on, anyone
  who can reach the unit on the LAN reads the whole `/api/state` document:
  heat pump state and setpoint, sensor values, IP address, signal strength,
  firmware version, uptime and free memory. Secrets are never in it. It cannot
  change anything. Browsers on other sites cannot read it (no CORS headers),
  but a script on the LAN can.
- **No signed images**: whoever holds an admin session (or the hardware) can
  flash anything.
- **Setup AP key derivable from beacons**: the key is the station MAC, the AP's
  MAC is by default the station MAC + 1 and the SSID shows its last three
  bytes. Anyone in radio range can join, and decrypt setup traffic they record.
- **A power cycle re-opens the window**: an unclaimed device can be claimed from
  radio range in the 10 min after every power-on. Claim it right after install.
- **Login backstop as denial of service**: an attacker who keeps changing
  address can reach the global lock and, by retrying as each lock ends, keep the
  owner from logging in for as long as the attack lasts. Open sessions keep
  working; a button hold gives only a short gap (until 20 more counted
  failures). One source guessing nonstop locks only itself. Trusted-browser
  device cookies remain the future option (`decisions.md`).
