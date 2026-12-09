# Target design: environment sensors

One sensor family per firmware build, chosen at compile time to keep the image
small. Everything outside `sensors/` sees only `IEnvSensor` and `EnvReading`.

## Build selection
| PlatformIO env | Macro | Sensor | Extras |
|---|---|---|---|
| `atoms3` (default) | `E4M_SENSOR_BME688` + `E4M_BSEC2` | M5 ENV Pro (BME688) | IAQ via BSEC2 |
| `atoms3-nobsec` | `E4M_SENSOR_BME688` | ENV Pro | raw T/RH/P/gas only |
| `atoms3-env4` | `E4M_SENSOR_ENV4` | ENV IV (SHT40 + BMP280) | - |
A build with zero or two sensor macros fails at compile time (`#error`).

## Interface (pure core)
```
struct EnvReading { float t_c, rh_pct, p_pa, gas_ohm, iaq, static_iaq,
                    co2eq_ppm, bvoc_ppm, gas_pct, dew_point_c,
                    abs_humidity_gm3; uint8_t iaq_accuracy;
                    bool valid_climate, valid_iaq;
                    int8_t ventilate, humidify; float outdoor_c;
                    RhGate rh_gate;
                    uint64_t at_us; }
// NaN / 0xFF / -1 = not available for this sensor or not yet valid
struct IEnvSensor { kind(); begin(); optional<EnvReading> poll(now_us);
                    uint64_t next_due_us(); }
```
`poll` never blocks longer than one I2C transaction burst; scheduling is by
`next_due_us()` (the sensors task sleeps until then).

## Behaviour
- Probe on boot; retry every 60 s while absent (hot-plug). Emit
  `SENSOR_PRESENT{present,kind}` on changes. A missing sensor is not an error:
  UI/MQTT simply omit the env block.
- **ENV IV**: SHT40 high precision, no heater; BMP280 normal mode, temperature
  x2, pressure x16, IIR filter x16. Drivers and compensation math are our own
  pure code, tested against datasheet reference vectors. Sample every 5 s.
- **BME688 raw**: forced/parallel mode via the Bosch BME68x SensorAPI (BSD-3)
  or an own driver validated against it; heater profile for gas as in the
  Bosch reference (320 C / 150 ms). Sample every 3 s when BSEC2 on, 5 s off.
- **BSEC2**: low-power (3 s) sample rate, outputs: IAQ, static IAQ, CO2eq,
  bVOC, accuracy, compensated T/RH. State blob saved to NVS every 4 h and on
  planned reboot; restored at boot. Configuration blob selected at compile time.
  Binary fetched at build time (never committed); Bosch licence text referenced
  in the README. Build option `E4M_BSEC2=0` removes it entirely.
- Settings: `temp_offset_c` (-10..+10, default 0; self-heating compensation),
  `altitude_m` (-500..+5000, default 0).
- Derived: sea-level-reduced pressure
  `p0 = p / (1 - altitude_m / 44330) ^ 5.255` (shown/published only when
  `altitude_m` is set; station pressure always).
- Units: Celsius, % RH, Pa internally. UI/MQTT present hPa. Fahrenheit is a
  UI-only preference (see decisions.md).
- Publish cadence and deadbands: defined in `mqtt.md` "Environment data
  contract" (default 30 s, min 10 s, immediate on significant change, 5 s
  minimum gap). API/SSE push every reading.
- **Derived values (pure functions, tested):** with T in C, RH in %, es in hPa:
  `es = 6.112 * exp(17.62 T / (243.12 + T))`;
  `g = ln(RH/100) + 17.62 T / (243.12 + T)`, dew point `= 243.12 g / (17.62 - g)`;
  absolute humidity `= 216.7 * (RH/100 * es) / (273.15 + T)` g/m3. Golden
  checks: 20 C / 50 % RH -> dew point 9.26 C, 8.62 g/m3.
  Valid for -45..60 C and RH 1..100; outside that, omit.
- `valid_climate`: sensor answered within 3 sample periods and T/RH/p are in
  the sensor's specified range. `valid_iaq`: `iaq_accuracy >= 2`.
- Placement guidance (README): keep the sensor away from the heat pump outlet,
  sunlight and the device's own heat; use `env.temp_offset_c` for residual
  self-heating.

## Tests
- Compensation math: golden values from datasheet worked examples.
- Scheduler: fake clock proves `next_due_us` handling, no drift, hot-plug.
- Fake `II2c` for NACK, short read, CRC error (SHT40) handling.

## Self-heating compensation (as implemented)
`env.temp_offset_c` corrects temperature AND humidity: ambient T = measured T
+ offset; ambient RH = RH_measured * es(T_measured) / es(T_ambient), clamped to
0..100 (same Magnus `es`). Dew point and absolute humidity use the ambient
pair, so the dew point is unaffected by sensor heating. `valid_climate` checks
the raw measured values. Offset 0 leaves RH bit-identical. BSEC2 builds that
let BSEC compensate internally must not apply the offset twice.

## Demand flags
Two booleans for the later ventilation and humidifier controllers, computed on
the sensors task (`DemandTracker`) right after the derived values and carried
in every `EnvReading`. `rh` is the ambient (offset-corrected) humidity; `iaq`
is `static_iaq`, else `iaq`, and counts only while `valid_iaq`.

| Flag | Turns ON when | Turns OFF when |
|---|---|---|
| `ventilate` | `iaq >= vent_iaq_on` or `rh >= on` (below) | (`iaq <= vent_iaq_off` or no usable IAQ) and (`rh <= off` or humidity not allowed) |
| `humidify` | `rh <= humid_rh_on` | `rh >= humid_rh_off` |

`on` and `off` are the humidity limits of `ventilate`; "humidity not allowed"
means no limits are in force, see "Humidity limits for `ventilate`". IAQ
switches the flag on its own, whatever the outdoor feed or the season say.

- The condition must hold on every reading for `demand_dwell_s` (both
  directions, 0 = at once). Anything else keeps the state and restarts the
  timer. The flags are independent.
- The way back is timed from the switch, so each state also lasts at least
  `demand_dwell_s`: no short cycling of the devices that follow a flag.
- Builds without IAQ (ENV IV, BME688 without BSEC2) use humidity only.
- Fail-safe: without `valid_climate` both flags are unknown (-1, omitted on
  every output) and restart from off with fresh timers. The same happens when
  the sensor is lost, and at boot (state is not persisted).
- The first valid reading says off; "on" needs a full dwell.
- Settings apply live from the next reading: the state is kept, a running timer
  continues if its condition still holds under the new thresholds.

| `env` setting | Default |
|---|---|
| `vent_iaq_on` / `vent_iaq_off` | 150 / 100 |
| `vent_rh_on` / `vent_rh_off` | 60 / 53 % |
| `humid_rh_on` / `humid_rh_off` | 37 / 44 % |
| `demand_dwell_s` | 900 s |

## Humidity limits for `ventilate`
Humidity alone only matters where it can cause damage: cold, damp walls in
winter. So humidity switches `ventilate` in exactly one of three ways,
chosen by `env.out_src` and `env.season_on`:

| Setup | Humidity switches `ventilate` |
|---|---|
| `out_src` is `mqtt` or `rest` | only while the outdoor value is fresh (`out_max_age_min`, 0 = never stale) and the outdoor temperature is below the indoor dew point; limits follow the mould model |
| `out_src` is `none`, `season_on` set | only inside the winter months (`winter_from`..`winter_to`, inclusive, wrapping over New Year), with the fixed `vent_rh_on` / `vent_rh_off` |
| `out_src` is `none`, `season_on` off (default) | never |

With an outdoor source, a missing or stale value means "humidity does not
switch the flag" (it never falls back to the season). A running `ventilate`
then ends on IAQ alone. A reply that cannot be used (error, bad JSON, wrong
path, out of range) is dropped and the previous value ages normally. `EnvReading.outdoor_c` carries the fresh
value (NaN otherwise) to the API and the web UI.

`EnvReading.rh_gate` (`RhGate`) says which row of the table applies right now,
so the web UI can show why humidity is not counted. It is evaluated on every
reading and does not depend on IAQ or on the flag's state:

| `rh_gate` | Token | Meaning |
|---|---|---|
| `Active` | `active` | humidity switches `ventilate` with the limits above |
| `NoSource` | `no_source` | no outdoor source and `season_on` off |
| `NoValue` | `no_value` | outdoor source set, value missing or stale |
| `Warm` | `warm` | fresh outdoor value, but not below the room's dew point |
| `Summer` | `summer` | `season_on`, but the local month is outside the winter months |
| `NoClock` | `no_clock` | `season_on`, but the clock is not set |
| `Unknown` | (omitted) | no usable climate data |

Mould model: the coldest wall is assumed at `T_wall = T_out + f (T_in - T_out)`
with `f = wall_factor_pct / 100` (default 0.70; a higher value means better
insulation or a wall far from the outside). Mould grows at 80 % RH at the
wall, so the room limit is `on = 80 % * es(T_wall) / es(T_in)`, clamped to
45 %..`vent_rh_on`; `off = on - (vent_rh_on - vent_rh_off)`. The gate "outdoor
below indoor dew point" keeps the flag off when outdoor air holds more water
than the room, where ventilating would make it wetter.

Outdoor input (`components/outdoor`, `mqtt.md`):
- MQTT: the payload of `out_topic`; retained messages are ignored.
- REST: `GET out_url` every `out_poll_min`, `http` or `https` (up to 3
  redirects). The poller task exists only while `out_src` is `rest`. TLS waits for a valid clock and checks the server certificate
  against the ESP-IDF certificate bundle. After an error the next try comes
  after 30 s, doubling up to the poll interval.
- Both read `out_path` from the JSON (empty = bare number). The unit is
  Fahrenheit when `unit.display_f` is set, else Celsius. Values outside
  -50..60 C are dropped.
- Changing `out_src` forgets the last value.

**Season fallback limits.** The season is a calendar guess, not a weather
measurement. A warm spell inside the winter months still allows humidity to
switch the flag, a cold spell outside them does not, and there is no
hemisphere setting: the user picks the months (a southern site chooses
`winter_from` 5 .. `winter_to` 9, a mountain site longer periods). With an
outdoor source none of this applies. The date comes from the local time
(`net.tz_*`); without a valid clock humidity never switches the flag.

The flags are INDOOR-based. Without an outdoor source a consumer must still
compare outdoor conditions before ventilating, for humidity in particular the
absolute humidity: outside air that holds more water than inside air
(`abs_humidity`) makes the room wetter.
