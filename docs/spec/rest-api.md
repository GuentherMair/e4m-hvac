# Target design: REST API

JSON over HTTP/1.1 on port 80, plus one SSE stream. Pure `api/core` maps a
`Request` value (method, path, query, selected headers, body <= 4 KB, remote
interface = sta|ap, peer address) to a `Response` value; the `esp_http_server` glue only
translates. Auth/CSRF rules are in `security.md` and enforced by the router
through one function, never by handlers.

The router decides in two steps. `admit` sees only method, path and headers and
either refuses (401, 403, 413, 429, wrong content type or length), asks for the
body with its deadline, or needs none; `handle` then repeats the checks and
dispatches. No body byte is read before `admit` allowed it.

## Conventions
- Success bodies are JSON objects; `204` where nothing to return.
- Errors: `{"error":"<code>","field":"<optional>"}` with HTTP 400 (`json`,
  `invalid`, `range`, `length`, `format`, `cross`), 401 (`auth`), 403
  (`csrf`, `forbidden`), 404, 409 (`busy`, `link`), 413 (`too_large`),
  429 (`locked`, with `Retry-After`), 503 (`not_ready`). A body that does not
arrive in time gets httpd's own 408 (plain text) and the connection closes.
`PUT /api/auth/password` and `POST /api/setup` answer 409 `busy` when the
admin record changed while the key was derived. Codes are stable and
  English; the SPA maps them to its string table.
- Non-GET requests need header `X-E4M: 1` and `Content-Type: application/json`
  (except the OTA upload, `application/octet-stream`).
- Same tokens as MQTT (`mqtt.md` "Tokens").
- Secrets never appear in responses; `*_set` booleans instead.
- Caching: assets `ETag` + `Cache-Control: no-cache`; API `no-store`.

## Routes
| Method | Path | Auth | Purpose |
|---|---|---|---|
| GET | `/` , `/assets/*` | none | SPA (gzip, `Content-Encoding: gzip`) |
| GET | `/api/hello` | none | `{name, fw, setup, auth_required, admin_set, auth_fault, lang}` |
| POST | `/api/login` | none | body `{password}` (<= 1536 B) -> 204 + `Set-Cookie: sid` |
| POST | `/api/logout` | session | 204, cookie cleared |
| GET | `/api/state` | session; none while `net.public_state` is on | whole snapshot (below); the open read is for the station side only |
| GET | `/api/events` | session | SSE stream |
| POST | `/api/hvac` | session | patch `{power?,mode?,setpoint?,fan?,vane?,wide_vane?}` -> `202 {"id":n}`; outcome arrives on SSE `cmd` |
| POST | `/api/hvac/remote_temp` | session | `{"temp":21.5}` or `{"temp":null}` |
| GET | `/api/config/{net,mqtt,unit,env}` | session | group values, secrets as `*_set` |
| GET, PUT | `/api/config/mqtt/ca` | session | CA certificate of the broker: PUT `{"pem":"..."}` (empty removes it), answer `{"set","bytes","public"}`; never read back. `public`: this build also trusts the public authorities |
| PUT | `/api/config/{group}` | session | patch (settings.md semantics) -> 200 with new values, or 400 with `field` |
| PUT | `/api/auth/password` | session | `{current, new}` -> 204 (invalidates other sessions) |
| GET | `/api/wifi/scan` | setup | up to 20 `{ssid,rssi,secure}`; rate-limited |
| POST | `/api/setup` | setup | `{ssid,psk,hostname?,admin_password?}` (<= 1536 B) first-boot/provisioning, AP interface only; 5 per rolling 60 s, then 429 |
| GET | `/api/log?since=<seq>` | session | ring snapshot `{seq, lines:[{n,t,l,m}]}` |
| PUT | `/api/debug` | session | `{mqtt_log?,packets?,log_level?}` runtime-only |
| POST | `/api/ota` | session | raw image body -> `202`, progress on SSE `ota`; reboots on success |
| POST | `/api/reboot` | session | 202, reboots after the response is flushed |
| POST | `/api/factory-reset` | session | `{"confirm":"reset"}` -> 202, erases NVS, reboots |
| any | unknown path | none | in setup AP: redirect to `/` (captive); otherwise SPA fallback for non-`/api` GET, 404 for `/api` |

"setup" auth = setup mode active **and** request arrived on the SoftAP
interface.

## `GET /api/state`
```json
{"hvac":{"link":true,"stale":false,"power":"on","mode":"cool","setpoint":22.0,
  "fan":"auto","vane":"auto","wide_vane":"c","isee":false,"room_temp":23.5,
  "operating":true,"compressor_hz":30,"remote_active":false},
 "limits":{"min":16,"max":31,"step":1,"heat":true,"extended":false,
  "display_f":false},
 "env":{"present":true,"kind":"bme688","temperature":22.4,"humidity":41.2,
  "pressure":1008.3,"dew_point":8.6,"abs_humidity":8.1,"gas_kohm":152.3,
  "iaq":48,"iaq_accuracy":3,"ventilate":false,"humidify":false,
  "valid":{"climate":true,"iaq":true}},
 "net":{"ip":"192.168.1.20","rssi":-58,"mqtt":true,"ap":false},
 "sys":{"fw":"1.0.0","uptime_s":86400,"heap_free":182000,"setup":false,"ota":"idle",
  "time":{"epoch":1768478400,"offset_min":60}}}
```
`env.ventilate` and `env.humidify` (also on the SSE `env` event) are the demand
flags of `sensors.md`, omitted while unknown. `env.outdoor` is the fresh
outdoor temperature in C (like `env.temperature`), omitted without a source or
while its value is missing or stale. The web UI shows it, read-only, as "Last
value" on the Outdoor tab of Setup → Sensor.
`env.vent_rh` (also on the SSE `env` event) says why humidity does or does not
switch `ventilate` right now: `active`, `no_source`, `no_value`, `warm`,
`summer` or `no_clock` (`sensors.md` "Humidity limits for `ventilate`"). It is
omitted while the climate data is unusable. The Ventilate tab of Setup →
Sensor greys out the humidity thresholds and shows the reason unless it is
`active`.
`sys.time` is the device clock: `epoch` in UTC seconds, `offset_min`, the
offset in force now (daylight saving included, `net.tz_*`), and `clock_12h`,
which mirrors `net.clock_12h`. It is omitted until SNTP has set the clock (not
before 2024-01-01); the web UI shows the local date and time from it under
every signed-in page.
`env` is `{"present":false}` when no sensor responds. `env.valid.iaq` exists on
BSEC2 builds only; elsewhere (ENV IV, BME688 without BSEC2) `valid` is
`{"climate":true}`.
`limits.extended` is the unit's 0.5 C latch (learnt from the link, sticky since
boot); `limits.display_f` mirrors `unit.display_f`, so the UI needs no extra
`GET /api/config/unit`. `hello.admin_set` tells the setup view whether a USABLE
admin password exists (hide the password fields; `POST /api/setup` with
`admin_password` then answers `cross`). `hello.auth_fault` is true when a
stored admin record cannot be used (corrupt, newer schema) or could not be
loaded: `admin_set` is then false, nobody can log in, and setup opens ONLY
through the button (3 s hold, 10 min window; no power-on window); the UI shows
a notice. Setting a new password in that setup repairs the fault.

`hello.setup` is true only while the setup window is open AND the caller is on
the SoftAP (`security.md` "Setup mode"). What the SPA shows without a session:

| `setup` | `admin_set` | `auth_fault` | View |
|---|---|---|---|
| true | any | any | setup |
| false | true | false | login |
| false | false | false | unclaimed, window closed or station side: notice "hold the button", polls `hello` |
| false | false | true | login with the fault notice |

429 `locked` always carries `Retry-After` in seconds and is answered before the
body is read; a refused call checks and counts nothing.
- `POST /api/login`, `PUT /api/auth/password`: the longer of the caller's source
  lock (<= 300 s) and the global lock (<= 60 s); see `security.md`.
- `POST /api/setup`: until the oldest of the last 5 attempts is 60 s old.

## `/api/config/env`
```json
{"temp_offset_c":0.0,"altitude_m":0,"vent_iaq_on":150,"vent_iaq_off":100,
 "vent_rh_on":60,"vent_rh_off":53,"humid_rh_on":37,"humid_rh_off":44,
 "demand_dwell_s":900,"out_src":"none","out_topic":"","out_url":"",
 "out_path":".temperature","out_poll_min":10,"out_max_age_min":120,
 "wall_factor_pct":70,"season_on":false,"winter_from":11,"winter_to":3}
```
GET returns all fields; PUT takes any subset (rules in `settings.md`) and
answers with all of them. `out_src` is `none`, `mqtt` or `rest`; `mqtt`
without `out_topic` and `rest` without `out_url` answer `invalid` on that
field. `/api/config/net` gained `tz_offset_min` (minutes, multiples of 15),
`tz_dst` (`none`, `eu`, `us`, `au`, `nz`) and `clock_12h` (boolean, default
`false`; "Time format" in Setup → Device).

`net.public_state` (boolean, default `false`; "State without login" in Setup →
Device) lets anyone on the station side `GET /api/state` without a session or
cookie, for controllers that only read, such as a ventilation unit. The
answer is the same document a session gets. Nothing else opens: the event
stream, the logs, every config group and every change still need a session,
and a request over the setup access point still gets 401. The switch is read on
every request, so turning it off closes at once. The page and `GET /api/hello`
are unchanged.

## SSE `/api/events`
`Content-Type: text/event-stream`, `retry: 3000`. Events (data = JSON):
`state` (full snapshot, sent on connect), `hvac`, `env`, `net`, `cmd`
(`{id,ok,error?}`), `ota` (`{state,percent}`), `log` (`{n,t,l,m}`), `ping` every
15 s, `reboot` (`{}`, the last frame before a planned restart). Max 3 concurrent streams; the oldest is dropped when a fourth opens.
Slow clients are dropped, never buffered unboundedly (per-client queue <= 8
messages, writes time out after 300 ms and a failed write skips the closing
chunk). Command results travel on their own 32 slot queue to the SSE task, so
a burst does not lose `cmd` frames.

A stream ends (and the browser reconnects, getting 401 when the session is
gone) when its session dies: logout, password change, idle expiry or the 12 h
limit, checked on every wake-up of the SSE task and right after any non-GET
request. The stream never touches the idle timer (`SessionTable::alive`), so an
open tab alone does not keep a session open. On `SYS_REBOOTING` every stream
first gets its queued frames (so a final `ota` `done` or `cmd` is not lost),
then one `reboot` frame, and closes within 300 ms (`kSseFinishBudgetUs`; one
stalled write costs at most 100 ms and ends that stream); new ones get 503
until the restart (or `SYS_FACTORY_RESET_FAILED`). The SPA treats `reboot` like
the reboot overlay: it polls `/api/hello` and reloads.

## Security headers
HTML and asset replies (also 304): `Content-Security-Policy: default-src
'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src
'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'`,
`X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`,
`X-Content-Type-Options: nosniff`. API replies: `nosniff` and `Cache-Control:
no-store`. One table (`kDocumentHeaders` in `api/http_glue.hpp`); the mock
server sends the same and a test compares the two.

## Time limits (single httpd task)
One slow peer must not stall every other client.

| Request | Body cap | Body deadline |
|---|---|---|
| refused by `admit`, or a route without a body (any GET) | never read | none |
| login, setup (no session) | 1536 B, else 413 | 1 s |
| with a session | 4 KB, else 413 | 3 s |
| OTA, with a session | slot size | 4 KB per 5 s window |

- 1536 B covers the longest legal login or setup body with every character
  `\u`-escaped (about 1.2 KB).
- A body that misses its deadline gets httpd's 408 and the connection closes.
  Each read waits at most until the deadline.
- A reply that leaves a declared body unread carries `Connection: close`; httpd
  drains what arrives for at most 300 ms (`kCloseDrainUs`), then closes.
- `GET /api/events` with a declared body is 400 `format`.
- `recv_wait_timeout` is 2 s. Every request has a 5 s budget from its first byte
  (reads and writes pass a hook that refuses past it, a 1 s `esp_timer` watchdog
  shuts the socket down); replies leave in 1 KB slices. The OTA body is exempt.
- A socket number httpd reuses starts a fresh budget (`RequestWatch::opened`).

The task is single: an anonymous body delays others by about 1 s at most, an
authenticated one by 3 s. A dripped request **head** is read by httpd before any
of this and can still take up to the 5 s budget. Logic: `api/core/request_guard`.

## Sessions
Cookie details in `security.md`. `GET /api/hello` tells the SPA whether to show
Login, Setup, the button notice, or Control. Login attempts while locked
(per source address or globally) return 429.

## OTA flow
`Content-Length` required and <= slot size, else 413. Early header checks
(magic, chip id, project name) -> 400 `image` before writing. Stream writes in
4 KB chunks; any error aborts and keeps the running image. On success: reply
`202`, publish `ota` done, reboot after 1 s. See `security.md` for rollback.

## Tests (native)
Route x method x auth table (every route, anonymous/session/setup, with and
without `X-E4M`, from sta and ap); validation per field; secrets never echoed;
lockout timing with fake clock; SSE queue bounds; body limits (4 KB, 1536 B) and
refusal before the body (`test_admission`); malformed
JSON, wrong types, duplicate keys, huge numbers; captive redirects only in
setup AP; error code table is exhaustive.
