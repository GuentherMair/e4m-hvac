# Target design: HVAC driver (`cn105` + `hvac`)

Wire facts live in `docs/hvac-protocol.md` (read it first). This file defines
the target behaviour, which deliberately differs from the legacy library where
that library was blocking, lossy or defective.

## Split
| Part | Responsibility | Pure? |
|---|---|---|
| `cn105` | bytes <-> typed frames: stream decoder, encoders, value maps, checksum | yes |
| `hvac` | link state machine, polling, command pipeline, reconciliation, remote temp | yes (ports: `IUart`, `IClock`, `IEventSink`) |
| `hvac` glue | UART driver + one actor task + `esp_timer` wake-ups | no |

## cn105 contract
- Typed enums, no strings: `Power`, `Mode`, `Fan`, `Vane`, `WideVane`,
  `TimerMode` (decode only). String tokens belong to the API/MQTT layers.
- Decode never coerces: an unmapped wire byte yields `std::nullopt` for that
  field (legacy mapped everything unknown to the first entry). The driver keeps
  the previous value for that field and counts the event.
- `Decoder::feed(byte)` -> optional complete `Frame`. Resyncs on `0xFC`,
  rejects `N > 32`, rejects bad checksum/offsets 2-3, never reads past its
  buffer, tolerates byte-at-a-time delivery and garbage between frames.
- Encoders take a `SetContext {extended_temp, wide_vane_adj}` carrying the two
  latches the unit reports (see below) and a delta `SettingsPatch`.
- Setpoint is a float in 0.5 steps internally; legacy encoding is used unless
  the extended latch is on. Rounding: nearest 0.5 in extended mode; whole
  degrees otherwise (round half up, **not truncation**).
- Golden vectors V1-V10 and R1-R9 from the protocol doc are the first tests.

## Line
UART1, 8E1, 2400 baud, TX GPIO1, RX GPIO2 (Grove port A). RX needs the
internal pull-up: without it the line floats (mains hum, no reply on any
baud rate) on units wired as in the legacy setup. Verified on one unit.

## hvac state machine
```
IDLE -> CONNECTING -> CONNECTED
              ^            |
              +-- LOST <---+   (3 missed replies in a row, or 10 s of silence)
```
- `CONNECTING`: open UART at the current baud (2400 first), wait 1000 ms
  settle, send connect, wait up to 1500 ms for `7A`. After 2 failed attempts
  at 2400, alternate with 9600; remember the baud that worked (RAM only).
  Between attempts back off 2, 5, 10, 30, 60 s (cap 60 s). All timers are
  `esp_timer`/clock driven; **nothing blocks**.
- `CONNECTED`: emit `HVAC_LINK{true}`, immediately request settings.
- `LOST`: emit `HVAC_LINK{false}`; keep last values in the snapshot flagged
  stale; go to `CONNECTING`.
- The unit must work with no Wi-Fi and no MQTT; link state is independent.

## Polling
- One request in flight at a time; the next send waits for the reply or its
  1500 ms timeout, and for the minimum gap since the last send
  (`kMinSendGapMs = 1000`, protocol doc "constants").
- Rotation of info requests: `02` settings, `03` room temp, `06` status,
  spacing `kInfoGapMs = 2000` -> each value refreshes every ~6 s (legacy 12 s,
  because it also polled `04`, `05`, `09`). `04`/`05`/`09` replies are still
  accepted as liveness.
- After a set ack, request `02` as soon as the gap allows (read-back).
- Constants live in one table (`hvac/core/timing.hpp`) so hardware tuning is a
  one-line change; the 1000/2000 ms values are the conservative legacy values,
  not proven minimums.

## Reported state is the truth
- `HVAC_SETTINGS` is emitted whenever a settings reply differs from the last
  published one. External changes (remote control) therefore appear
  automatically. **There is no standing "wanted" state, no 30 s grace window
  and no reverting of remote-control changes** (legacy H-12).
- Latches updated from every settings reply: `extended_temp` (set when
  `P[11] != 0`; stays set until reboot, as in the library) and
  `wide_vane_adj` (high nibble == 8, overwritten each reply). `isee` is
  reported read-only.
- Room temperature prefers the extended field when non-zero.

## Command pipeline (`CMD_HVAC_SET`)
1. **Validate** against `Limits {min_c, max_c, step, heat_supported}` from
   settings and enum ranges: invalid -> `HVAC_CMD_RESULT{rejected, reason}`
   immediately; nothing reaches the wire. Reasons: `range`, `unsupported`,
   `invalid`.
2. If the link is not `CONNECTED` -> result `failed(link)`; commands are not
   queued across outages.
3. Queue depth 8. Waiting commands are merged field-wise (latest wins) into one
   delta packet; all merged `cmd_id`s share the outcome.
4. Send when the gap allows. Await `61` ack (1500 ms). No ack -> retry once,
   then `failed(timeout)`.
5. After ack, the next settings reply is the read-back: every patched field
   equal -> `applied`; otherwise resend only the mismatching fields, at most 2
   times, then `failed(mismatch)`. A non-integer setpoint on a unit without the
   extended latch is quantised before comparing (kills legacy resend loop H-11).
6. Result is emitted exactly once per `cmd_id`.

## Remote temperature (`CMD_REMOTE_TEMP`)
- Accepted range 10..41 C (`kRemoteTempMinC/MaxC` in `product_events.hpp`). A value
  outside it, or NaN, is **rejected, never clamped** (legacy had no range
  check, H-31): a failed sensor reporting -127 must not make the unit heat.
- REST and MQTT answer `range`. The driver refuses such a value too (defence in
  depth): it counts it (`remote_ignored`), keeps the active value and does not
  restart that value's timeout.
- Accepted values are rounded to 0.5 before encoding. The encoder also clamps
  to the range, as a last line of defence.
- While active, resend the latest value every 30 s (safe refresh; real unit
  timeout unknown - verify on hardware, then raise). If no new value arrives
  within `remote_temp_timeout_s` (default 300 s) send the disable packet and
  publish `remote_active=false`.
- Clearing (`CMD_REMOTE_TEMP{clear}`) sends the disable packet immediately.
- Remote temp state is part of the HVAC snapshot (`remote_active`).

## Events emitted
`HVAC_LINK`, `HVAC_SETTINGS`, `HVAC_STATUS` (on change, plus keep-alive
republish every 60 s so late subscribers converge via the snapshot anyway),
`HVAC_CMD_RESULT`, and when `debug.packets` is on `HVAC_PACKET{dir, len,
data[32], t_us}` (bounded; fixes legacy H-30 where unset bytes were reported).

## Tests (native)
- cn105: vectors, round trips, property fuzz (random bytes, truncation,
  one-byte feeding, oversize N), every map entry both ways, unknown bytes.
- hvac with fake unit + fake clock: connect/fallback/backoff schedule, loss
  after silence, command merge/ack/read-back/retry/timeout, remote-control
  change visible and **not** reverted, remote temp refresh/timeout/clear,
  extended and wide-vane latches, validation rejects (range, heat unsupported,
  bad enum), remote temp boundaries (a rejected value leaves the active one and
  its deadline alone), no result duplicated, no send before the min gap.
