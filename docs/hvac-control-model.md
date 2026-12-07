# HVAC control model (legacy behaviour)

This file describes the logical control model as the user sees it: the settings and status fields, their allowed values and defaults, the temperature limits, the Celsius/Fahrenheit rules as actually implemented, how commands from the web UI and MQTT are validated, and what is published or shown when.

Key facts: six controllable settings (power, mode, temperature, fan, vane, wide vane); setpoint limits default to 16 to 31 C; temperature is the only value that is range-checked; every other unknown value is silently replaced by a default (H-03); Fahrenheit support truncates instead of rounding (H-08).

Conventions: "current" = what the unit last reported, "wanted" = what the firmware wants to send, both explained in `hvac-protocol.md`. Where legacy behaviour is a bug it says "Legacy does X (defect). Intended: Y." Issue IDs (H-nn) point to `issues.md`.

## Settings fields

| Field | Type | Allowed values (canonical, upper case) | Unknown input becomes | Value before the first unit reply |
|---|---|---|---|---|
| `power` | string | `ON`, `OFF` | `OFF` | null |
| `mode` | string | `HEAT`, `DRY`, `COOL`, `FAN`, `AUTO` | `HEAT` | null |
| `temperature` | number, always degrees C inside the firmware | see "Temperature range and limits" | see below | `0.0` |
| `fan` | string | `AUTO`, `QUIET`, `1`, `2`, `3`, `4` | `AUTO` | null |
| `vane` (vertical) | string | `AUTO`, `1`, `2`, `3`, `4`, `5`, `SWING` | `AUTO` | null |
| `wideVane` (horizontal) | string | `<<`, `<`, `\|`, `>`, `>>`, `<>`, `SWING` | `<<` | null |
| `iSee` | bool, read-only | derived from the unit | not settable | `false` |

Rules for all string fields:

- Input is matched case-insensitively (`on`, `On` and `ON` are equal). Output is always the canonical spelling above.
- Fan and vane numbers are strings (`"2"`, not `2`).
- An unknown string never produces an error. It selects the default in the "Unknown input becomes" column. Legacy does this (defect, H-03). Intended: reject the command and report an error.
- In legacy encoding a setpoint whose `(int)(T + 0.5)` is outside 16..31 is replaced by 31 inside the library; in extended encoding it is rounded to 0.5 and clamped to 10..31. The application range check normally prevents both (see below).
- Defaults at boot: none. The firmware stores no HVAC state. After boot it adopts whatever the unit reports on the first settings reply, and any command that arrived before that reply is discarded. A later reconnect does not repeat this; from then on the unit's state is adopted by the 30 s rule in `hvac-protocol.md`.

## Status fields (read-only)

| Field | Type | Meaning | Value before the first reply |
|---|---|---|---|
| `roomTemperature` | number, degrees C, 0.5 resolution (whole degrees if the unit reports only the legacy encoding) | room temperature reported by the unit | `0.0` (indistinguishable from a real 0.0, H-19) |
| `operating` | bool | unit is actively working toward the setpoint | `false` |
| `compressorFrequency` | integer | raw compressor frequency byte | `0` |
| timers (mode, on/off set, on/off remaining, minutes) | not exposed | decoded by the library, never shown | mode `NONE`, all 0 |
| `iSee` | not exposed | | `false` |
| HVAC connected | bool | web `/status` page only; not in MQTT (H-37) | `false` |

## Unit configuration that shapes control

Stored in `unit.json` and applied only after a reboot (saving restarts the device).

| JSON key | Web form field | Values | Default | Runtime meaning |
|---|---|---|---|---|
| `hp_temp_unit` | `tu` | `"C"`, `"F"` | `"C"` | Fahrenheit only if exactly `"F"` |
| `hp_min_temp` | `min` | integer degrees C, stored as a string | `"16"` | lowest accepted setpoint |
| `hp_max_temp` | `max` | integer degrees C, stored as a string | `"31"` | highest accepted setpoint |
| `support_heat_mode` | `md` | `"all"`, `"nht"` | `"all"` | heat allowed unless exactly `"nht"` |

Save rules for min and max (web form to `unit.json`):

| Input | Stored value |
|---|---|
| Empty | min 16, max 31 |
| Min in 16..31 | as entered |
| Min outside 16..31 (including above 31) | 16 (reset, not clamped) |
| Max in 16..31 | as entered |
| Max outside 16..31 (including below 16) | 31 (reset, not clamped) |
| Min greater than max | stored as entered; every temperature is then rejected (H-10) |
| Value beyond 8 bits | the integer is narrowed to `uint8_t` before the range test, so it wraps modulo 256 (276 is stored as 20, -1 becomes 255 and is reset) (H-43) |

Legacy does not validate these values when loading `unit.json` (H-10). The form values are entered in the displayed unit and converted with the rules in "Fahrenheit and Celsius conversion"; the conversion uses the unit that was active before the save, so changing the unit and the limits in one save corrupts the limits (H-09).

## Temperature range and limits

| Limit | Value | Enforced by |
|---|---|---|
| Hardware range, whole degrees | 16 to 31 C, step 1 C | unit protocol (legacy encoding) |
| Hardware range, half degrees | 0.5 C steps, library clamps to 10..31 C | only if the unit reports extended encoding |
| Application limits | `hp_min_temp` to `hp_max_temp`, defaults 16 and 31, always inside 16..31 after a save | web `/cc` and MQTT command handlers |
| Comparison | inclusive on both ends, in degrees C after conversion. Web: on the whole-degree value (truncated, then narrowed to `uint8_t`, H-43). MQTT: on the unrounded float | |

`config.h` notes that the 16..31 range comes from the library's temperature map and should not be changed unless that map changes.

Out-of-range behaviour:

| Surface | Result |
|---|---|
| Web `/cc` | handler returns with no HTTP response; fields processed earlier in the same request (power, mode) are already applied, later ones (fan, vane, wide vane) are skipped (H-14) |
| MQTT `set` | handler returns silently; keys after `temperature` in the message are skipped; no settings publish, no error message (H-15) |

Control page buttons clamp client-side: `+` and `-` change the value by 1, clamp it to the configured min/max and submit the whole form. The script receives the limits in degrees C even in Fahrenheit mode (`issues.md` W-12), so in Fahrenheit mode any `+`, `-` or typed value is replaced by 31 (the Celsius maximum, for any realistic Fahrenheit value) and nothing is submitted. A value typed into the text field is not submitted by itself; it travels with the next submit triggered by any other control.

## No-heat mode flag

`support_heat_mode` (`all` = default, `nht` = no heat) exists for models without a heating function.

| Surface | Effect when `nht` |
|---|---|
| Control page | the `HEAT` option is rendered disabled; if the unit is in HEAT, no option is marked selected |
| Web `/cc` | none, `HEAT` is accepted |
| MQTT `set` | none, `HEAT` is accepted |
| Unknown mode strings | still become `HEAT` |

Legacy enforces the flag only in HTML (defect, H-20). Intended: reject `HEAT` and unknown modes in every command path when the flag is off.

## Fahrenheit and Celsius conversion

Everything inside the firmware and on the wire is degrees C. The `hp_temp_unit` setting only changes what the user sees and types.

Functions in `0_helpers.ino`:

| Function | Formula | Notes |
|---|---|---|
| `convertCelsiusToLocalUnit(T, F?)` | F: `round(1.8 x T + 32)`; C: `T` | `round()` is half away from zero; result is a whole number stored in a float |
| `convertLocalUnitToCelsius(T, F?)` | F: `(T - 32) / 1.8`; C: `T` | no rounding |

Legacy does not use the library helpers `FahrenheitToCelsius` (rounds to nearest 0.5) and `CelsiusToFahrenheit` (rounds half up).

### Where each rule is applied

| Surface | Steps | Result for 22.5 C setpoint (C mode / F mode) |
|---|---|---|
| Control page, setpoint display | convert, add 0.5, cast to int (`int(x + 0.5)`) | `23` / `73` |
| Control page, room temperature display | convert, Arduino `String(float)` (2 decimals) | `22.50` / `73.00` |
| Web `/cc` temperature input | `toFloat()`, F to C without rounding, cast to int (truncation toward zero) and stored in a `uint8_t` (wraps modulo 256, H-43), compare with min/max, then compare with `int(current setpoint)`; send the whole-degree value | whole degrees only; half degrees cannot be set |
| MQTT `settings.temperature` | convert, cast to int, convert to a string | `"22"` / `"73"` (C truncates, F rounds) |
| MQTT `status.roomTemperature` | convert, keep as a number | `22.5` / `73.0` |
| MQTT `set.temperature` | JSON number (or numeric string) in the displayed unit, F to C without rounding, range check on the float, `setTemperature(float)` | see "Library rounding" |
| Unit page min/max display | convert, cast to int | whole degrees |
| Unit page min/max save | F to C, `String(float)` such as `"18.33"`, then `toInt()` (truncation), then the save rules above | truncation, old unit flag (H-09) |
| Environment topic temperature | convert once per sample (round to whole F) | no truncation |

So the same 22.5 C setpoint is shown as 23 on the control page, published as `"22"` on MQTT, and the room temperature keeps its half degree. Legacy does this (defect, H-26). Intended: one rule for all surfaces, and the half degree preserved wherever the unit supports it.

### Library rounding for MQTT setpoints

| Unit mode | What `setTemperature(T)` stores | What is sent |
|---|---|---|
| Legacy encoding (default until the unit reports extended) | T unchanged if `(int)(T + 0.5)` is in 16..31, else 31 | `31 - (int)T`: truncation, so 22.9 sends 22 |
| Extended encoding | T rounded to nearest 0.5, clamped to 10..31 | `2T + 128` |

In legacy encoding a non-integer wanted value never equals the integer the unit reports back, so the library resends the same set packet about every 3 s until the 30 s grace period ends (H-11). F commands over MQTT trigger this for almost every value.

### Fahrenheit round trip as implemented

Left: the setpoint in C and how the control page displays it. Right: the C value the web handler applies when that displayed F number is sent back (truncation).

| Setpoint C | Displayed F | Applied C when displayed F is sent | Round trip |
|---|---|---|---|
| 16 | 61 | 16 | ok |
| 17 | 63 | 17 | ok |
| 18 | 64 | 17 | wrong |
| 19 | 66 | 18 | wrong |
| 20 | 68 | 20 | ok |
| 21 | 70 | 21 | ok |
| 22 | 72 | 22 | ok |
| 23 | 73 | 22 | wrong |
| 24 | 75 | 23 | wrong |
| 25 | 77 | 25 | ok |
| 26 | 79 | 26 | ok |
| 27 | 81 | 27 | ok |
| 28 | 82 | 27 | wrong |
| 29 | 84 | 28 | wrong |
| 30 | 86 | 30 | ok |
| 31 | 88 | 31 (web); rejected over MQTT because 31.11 is above 31 | ok on web |

Six of 16 setpoints fail the round trip (18, 19, 23, 24, 28, 29 C; recomputed with float arithmetic). The control form posts the whole form, including the displayed setpoint, on every change. In Fahrenheit mode, changing any other control (fan, mode, vane) while the setpoint is 18 C posts 64 F, which truncates to 17 C: the setpoint silently drops by 1 C (H-40). The `+`/`-` buttons cannot trigger this, because in Fahrenheit mode they never submit (see "Temperature range and limits"). Intended: convert F to C by rounding to the nearest supported step (1 C, or 0.5 C when the unit reports extended encoding), apply the limits after rounding, send only changed fields, and use that one function everywhere.

Celsius mode has the same effect for half degrees: a unit reporting 22.5 C shows `23` on the page, and the next change of any other control posts 23, which differs from `int(22.5)` = 22 and moves the setpoint to 23 C (H-40).

## How commands are validated

### Web: `POST /cc`

The control page posts the whole form (`power`, `mode`, `temp`, `fan`, `vane`, `widevane`, all lower case) on every change. Handler behaviour:

1. Fields are processed in the order power, mode, temp, fan, vane, widevane. Missing fields are skipped.
2. Each string field is compared with strcmp (case-sensitive) with the current value, not the wanted value. Only a difference calls the setter, so re-sending a value that is already wanted but not yet reported is not skipped, while re-sending the current value is ignored. A pending change therefore cannot be cancelled by asking for the reported value again (H-45); the same holds for the temperature, which is compared with `int(current setpoint)`.
3. Strings are not checked against the allowed lists; the library coerces unknown ones (see "Settings fields").
4. The temperature is checked as described in the conversion table. The comparison with the current setpoint uses whole degrees.
5. If at least one field changed, the handler calls the settings publish function (MQTT `settings`, still showing the old state) and answers HTTP 200 JSON `{"msg": "Settings applied."}`. If nothing changed it answers `{"msg": "No settings changed."}`.
6. No check that the unit is connected or that the first settings reply arrived: in those states the current strings are null and the string compare dereferences a null pointer (defect, H-13). No effective authentication (defect, H-01).

### MQTT: `<base>/<name>/set`

Full key list in `mqtt-legacy.md`. Validation is the same as the web path: no type or enum checks, temperature range check only. Additional behaviour: a non-string value for a string field is a null pointer and crashes the firmware (defect, H-02).

### Comparison

| Check | Web `/cc` | MQTT `set` |
|---|---|---|
| Value type | strings only (form) | none; non-string crashes (H-02) |
| Case | setter is case-insensitive | same |
| Unknown enum value | coerced to default | coerced to default |
| Temperature parse | `toFloat()`, garbage is 0, out of range | JSON number or numeric string, garbage is 0, out of range |
| Temperature rounding | truncation to whole degrees | none in the app, library rule above |
| Temperature range | `hp_min`..`hp_max` | same |
| Heat restriction | none | none |
| Authentication | `checkLogin`, ineffective (H-01) | broker only |
| Feedback on error | none (request hangs) | none |

## When a command takes effect

1. The handler stores the wanted value and records the time of the change.
2. The firmware publishes the current settings immediately. These are still the old values (H-17).
3. On the next poll with no read pending, the library sends a set packet containing only the changed fields (`hvac-protocol.md`, "update()").
4. After the unit acknowledges, the library requests settings, reads the reply 1 s or more later, and the settings-changed callback publishes the new values.

Expected delay from command to the new value on MQTT: about 3 to 6 s (estimated from the timing constants, not measured). If the unit acknowledges but does not apply the command, the library retries until 30 s after the last command and then discards the wanted value and adopts the unit's state. If the unit sends no acknowledgement at all, the retries never stop (H-41). A change made with the remote control within 30 s after a command is reverted (H-12). Commands that arrive before the first settings reply after boot are discarded without any feedback (H-44).

## What is published or shown, and when

### MQTT (details in `mqtt-legacy.md`)

| Data | When |
|---|---|
| `settings` | once after the boot connect attempt (possibly null fields), whenever the unit's reported settings change, and at the end of every processed `set` message |
| `status` | at most once per 30 s, driven by the main loop every pass and by library callbacks (room temperature, operating, timers change); once unthrottled after the boot connect attempt |
| nothing | HVAC connection state, timers, `iSee`, wanted values |

### Web UI

| Page | Content | Updates |
|---|---|---|
| `/control` | current settings, room temperature; options from the lists above | rendered once per page load, no auto refresh; the form posts silently with no visible feedback |
| `/control` when HVAC not connected | HTTP 302 to `/status` with a 3 s refresh header | |
| `/status` | HVAC connected or not, HVAC retry interval (60 s), MQTT state code, Wi-Fi RSSI, environment sensor values | per page load |

Both pages show current (unit-reported) values, never wanted values, so a change sent a moment ago snaps back until the unit confirms.

## Open questions

- Whether real units accept `HEAT` when the model has no heating function is unknown; the legacy flag only hides the option.
- Accepted half-degree range and whether all units report extended encoding on the first settings reply are not determinable from the sources.
- Whether a mode change while the unit is OFF turns the unit on is up to the unit and not visible in the sources.
- Float formatting of JSON numbers (for example `22.0` versus `22`) is produced by ArduinoJson; it was not verified on a device.
