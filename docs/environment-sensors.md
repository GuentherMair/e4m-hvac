# Environment sensors: legacy ENV unit behaviour and planned ENV Pro (BME688)

The first sections record exactly what the legacy firmware does with the M5Stack ENV unit (SHT40 + BMP280 on I2C): schedule, configuration, units, formulas and failure behaviour. The section "Planned: ENV Pro (BME688)" is **reference for new work only**: facts about the Bosch BME688 and BSEC2 collected from the local libraries; the legacy firmware never used them.

Evidence labels: **legacy** = old firmware source; **library** = confirmed in `M5Unit-ENV` 1.3.1, `bsec2` 1.10.2610 or `BME68x Sensor library` 1.3.40408; **datasheet** = general sensor knowledge not present in any local source; **inferred** = deduced.

## What the legacy firmware measures

| Quantity | Chip | Raw unit | Where it ends up |
|---|---|---|---|
| Relative humidity | SHT4x (SHT40) | %RH, clamped to 0..100 | MQTT `humidity`, status page |
| Temperature | **BMP280** (not the SHT4x) | °C, 0.01 resolution | MQTT `temperature` + `temp_unit`, status page |
| Pressure | BMP280 | Pa (whole numbers) | MQTT `pressure` (Pa), status page (hPa) |
| Altitude | BMP280 driver | m | MQTT `altitude`, status page |

The unit matches the M5Stack **ENV IV** (library `UnitENV4` = SHT40 + BMP280; library). The whole feature is compiled in only when `M5STACK_ENV_UNIT` is defined, and that requires `M5STACK_ATOM_S3` (it provides the I2C pins).

The SHT4x temperature (`sht4.cTemp`) is read by the driver but discarded; only its humidity is used. Whether the BMP280 temperature was chosen on purpose is unknown.

## I2C bus and addresses

| Item | Value | Evidence |
|---|---|---|
| Bus | `Wire` (I2C port 0), SDA = GPIO38, SCL = GPIO39 | legacy; pin names verified in `M5Unified` (internal I2C of AtomS3 family) |
| Speed | 400 kHz | legacy |
| SHT40 address | 0x44 (0x45 also defined by the library, not used) | legacy, library |
| BMP280 address | 0x76 (`BMP280_I2C_ADDR`; the library header defines no alternative) | legacy, library |
| Detection | I2C address acknowledge only; no chip-ID check | library |
| Pull-ups | None configured in firmware; they are on the unit | inferred |
| Bus init | Each driver's `begin()` calls `Wire.end()` then `Wire.begin(sda, scl, freq)`, so the bus is initialised twice | library; legacy comment says the same |

M5's own libraries (`M5AtomS3`, `M5Unified`) are deliberately not used: a legacy comment says they add about 100 KB and break I2C to the ENV unit (author's claim, not reproduced here). The LED is therefore driven with FastLED directly.

## Initialisation

Runs once in `setup()`, before the LED is initialised. A sensor that does not answer is logged (debug builds) and skipped for the whole run: there is no later probing and no hot-plug.

| Sensor | Setting | Value | Meaning |
|---|---|---|---|
| SHT4x | Precision | high (command 0xFD) | single-shot, library waits 10 ms |
| SHT4x | Heater | none | no heater pulse |
| BMP280 | Mode | normal | free-running conversions |
| BMP280 | Temperature oversampling | x2 | |
| BMP280 | Pressure oversampling | x16 | |
| BMP280 | IIR filter | x16 | slow response: a step reaches about 75 % after roughly 22 output samples (datasheet) |
| BMP280 | Standby time | 500 ms | pause between conversions |

The library `begin()` first applies its own defaults (x16/x16, filter off, 1 ms standby) and the firmware then overrides them. With these settings a BMP280 conversion takes roughly 45 ms plus 500 ms standby, so the chip refreshes about 1.8 times per second and the x16 filter needs roughly 12 s to follow a step (datasheet; not in local sources). The firmware reads it every 5 s, so it always gets a filtered, slow-moving value.

## Sampling and publishing schedule

| Activity | Period | Where | Notes |
|---|---|---|---|
| Read sensors into cache | 5 s (`ENVUNIT_REFRESH_MS`) | `loop()` via `sampleEnvironmentData()` | First read in the first loop pass (timer starts at 0) |
| Publish to MQTT | 30 s (`MQTT_ENVUNIT_REFRESH_MS`) | same function | Independent timer; sends the cached values; topic `<mqtt_topic>/<fn>/environment`; not retained; QoS 0 |
| Web status page | on request | async web task | Shows cached values, never triggers a read |

The publish also runs in setup-portal mode and when MQTT is not configured; there it goes to an empty topic while disconnected and is silently dropped. A publish at 30 s while MQTT is down is lost, not queued.

## Published payload and units

Topic `<mqtt_topic>/<fn>/environment`; JSON with keys in this order:

```json
{"humidity":45.2,"temperature":22.5,"temp_unit":"C","pressure":101325,"altitude":0}
```

| Key | Unit | Note |
|---|---|---|
| `humidity` | %RH | 0 when the SHT4x is missing |
| `temperature` | °C or °F | See next section |
| `temp_unit` | `"C"` or `"F"` | follows the unit setting |
| `pressure` | **Pa** | the web page shows the same value divided by 100 as hPa |
| `altitude` | m | pressure altitude, see below |

Decimal formatting is ArduinoJson 7's float output; a host test with ArduinoJson 7.4.2 printed `45.2`, `22.5`, `0` and `101325` without trailing zeros and rounded to 7 significant digits (`22.123456` became `22.12346`). The status page uses two decimals for every value (`rH`, `°C`/`°F`, `hPa`, `m`).

## Fahrenheit handling

Legacy converts the sensor temperature **at sampling time**: with Fahrenheit selected, `env_temperature = round(1.8 × °C + 32)`, so it is a whole number of °F, and that converted number is what the web page and MQTT receive, together with `temp_unit`. Celsius values are passed through unrounded. Consequences:

- Fahrenheit output loses precision (whole-degree steps) and cannot be converted back exactly (defect; intended: keep °C internally, convert and round only when presenting).
- The unit can only change through the settings page, which restarts the device, so a stale-unit mismatch cannot happen at runtime.
- If the BMP280 is missing the value stays 0.0 and is published as `0` with `temp_unit` `"F"` even though 0 °F is not the converted reading of anything.

## Altitude, pressure and "device height"

### What the library computes

Every `bmp.update()` reads temperature, pressure and then calls `readAltitude()`, which reads the pressure **a second time** and applies

```text
altitude_m = 44330 × (1 − (p_hPa / 1013.25) ^ 0.1903)
```

The firmware never passes a reference pressure, so the reference is fixed at 1013.25 hPa (standard sea level). The result is a pressure altitude, not true height: near sea level one hPa of weather change moves it about 8.3 m (about 9 m at 1000 m), so a 30 hPa high-pressure day shifts the value by roughly 250 m. `update()` always returns true, even if the I2C read failed.

### What `device_height` does

The "Others" page stores `device_height` (whole metres, signed, label "Sea level of installation (in m)") in `others.json`. When that file is loaded at boot, legacy also computes an **expected pressure** for that height:

```text
pressure_at_device_height_Pa = round(101325 × (1 − 6.5 × device_height / 288150) ^ 5.255)
```

Behaviour of this value:

- It is shown only on the status page as `Pressure (@ <height>m): <value/100, 2 decimals> hPa`. It is not published to MQTT and does not influence `altitude`.
- Computation uses the standard atmosphere (288.15 K, 6.5 K/km; 288150/6.5 = 44330.77 m, exponent 5.255), result rounded to whole Pa.
- It is evaluated **only if `others.json` exists**. On a fresh device the variable stays `0.0` and the status page shows `0.00 hPa` instead of 1013.25 hPa (defect).
- No range check: the formula holds in the troposphere (up to about 11000 m); above about 44330 m the base becomes negative and the result is not a number.

Expected values and the altitude the library would report for exactly that pressure (verified by calculation):

| `device_height` (m) | Expected pressure (Pa) | hPa | Library altitude at that pressure (m) |
|---|---|---|---|
| -100 | 102532 | 1025.32 | -100.01 |
| 0 | 101325 | 1013.25 | 0.00 |
| 100 | 100130 | 1001.30 | 99.97 |
| 300 | 97773 | 977.73 | 300.02 |
| 500 | 95462 | 954.62 | 499.99 |
| 1000 | 89876 | 898.76 | 1000.04 |
| 1500 | 84559 | 845.59 | 1499.97 |
| 2000 | 79498 | 794.98 | 2000.06 |
| 3000 | 70113 | 701.13 | 3000.01 |

The two formulas are near-inverses (error under 0.1 m in this range), so `device_height` is a consistency reference for the user, not a calibration. Legacy shows both values and leaves the comparison to the human. Intended for a redesign: use `device_height` to derive a sea-level pressure (QNH = p / (1 − h/44330.77)^5.255) and/or to correct the reported altitude.

## Behaviour when a sensor is missing or fails

| Situation | Result |
|---|---|
| SHT4x not found at boot | `humidity` stays 0 forever, still published and shown (no flag, no null) |
| BMP280 not found at boot | `temperature`, `pressure`, `altitude` stay 0 forever, still published; in °F mode the temperature is 0 unconverted |
| Both missing | Zeros are published every 30 s; status page shows `0.00` |
| SHT4x read fails later | CRC check fails, `update()` returns false, last good humidity is kept silently |
| BMP280 read fails later | `update()` still returns true; the I2C helper leaves its buffer uninitialised on a failed transfer, so garbage can be published (library defect) |
| Wrong unit on the bus (e.g. ENV Pro) | SHT4x probe (0x44) and BMP280 probe (0x76) fail; behaves as "both missing" if the unit sits at 0x77 |
| Sensor appears after boot | Never used until the next reboot |

The SHT4x library sends the measure command followed by an extra byte (`0x01`) and ignores the transfer result; the sensor evidently tolerates it (inferred from working legacy behaviour). A rewrite should send only the single command byte.

## Timing and thread-safety remarks

- All I2C traffic happens in the main (loop) task. The web handlers never touch the bus, so there is no bus contention.
- `sht4.update()` blocks the main task for 10 ms inside the library (`delay`); `bmp.update()` performs three register reads (temperature, pressure, pressure again), well under 1 ms at 400 kHz.
- The cached `env_*` floats are written by the loop task and read by the async web task without locking. Each float is read atomically, but a page can show values from two different samples (benign).
- Timers use the `millis() > timeout` pattern, which misbehaves around the 49.7-day wrap: sampling and the MQTT publish would fire on every loop pass for up to 5 s / 30 s. See issue P-03 in `issues.md`.
- The only MQTT publish issued from the web task is the `settings` publish after `/cc` (`hpSettingsChanged()`); the environment publish and all other publishes run in the loop task, but they share the one PubSubClient with that web-task publish.

## Planned: ENV Pro (BME688), reference for new work, not legacy behaviour

**This part is not legacy behaviour.** The old firmware has no BME688 or BSEC code. With an ENV Pro unit connected the old firmware would find neither 0x44 nor 0x76 and publish zeros.

### BME688 basics (library)

| Item | Fact |
|---|---|
| Sensor | Bosch BME688 (and BME680); one driver covers both. Variant register separates "gas low" (BME680) from "gas high" (BME688); chip ID is 0x61 for both. |
| I2C address | 0x76 (`BME68X_I2C_ADDR_LOW`) or 0x77 (`BME68X_I2C_ADDR_HIGH`). `M5Unit-ENV` `UnitBME688` defaults to **0x77** (ENV Pro). |
| Measures | Temperature (°C, float), pressure (Pa), humidity (%RH), gas resistance (Ω). Floating-point output is on by default (`BME68X_USE_FPU` unless `BME68X_DO_NOT_USE_FPU`). |
| Replaces | One chip gives temperature, pressure and humidity, so it can replace both the SHT40 and the BMP280. |
| Oversampling | none, x1, x2, x4, x8, x16 per quantity. Bosch wrapper `setTPH()` defaults: temperature x2, pressure x16, humidity x1; `M5Unit-ENV` non-BSEC defaults: x2, x1, x16. |
| IIR filter | off, or coefficient 1, 3, 7, 15, 31, 63, 127. |
| Modes | sleep, forced (one cycle on demand), parallel, sequential. |
| Standby / ODR | 0.59, 10, 20, 62.5, 125, 250, 500, 1000 ms, or none. The library documents the setting as the sleep time in sequential mode. |
| Status flags | per sample: new data, gas valid, heater stable. |

### Gas heater and profiles

- The gas sensor works by heating a plate to a set temperature and reading its resistance; reducing VOCs lower the resistance.
- Heater temperature is in °C and the Bosch API caps it at **400 °C**. Heating time is in ms.
- Forced mode uses one temperature/duration pair. `M5Unit-ENV` non-BSEC defaults: 300 °C for 100 ms.
- Sequential mode uses a profile of up to 10 steps (temperature and duration each); parallel mode uses a temperature profile, per-step multipliers and one shared duration. BSEC states the usable profile length is 1 to 10.
- Heating-time register encoding (forced/sequential): 6-bit step times a factor of 1, 4, 16 or 64 ms, so up to 63 × 64 = 4032 ms.
- Heater self-heating biases the on-chip temperature and humidity; BSEC offers heat-compensated outputs for this reason.
- The Bosch API defines 0..60 °C, 900..1100 hPa and 20..80 %RH as limits for its **self-test**, not as operating limits.

### What BSEC2 adds

BSEC2 (Bosch Sensortec Environmental Cluster, algorithm release 2.6.1.0 per the library README) takes control of heater and sampling and turns raw readings into virtual sensors:

| Output | Unit / range | Note |
|---|---|---|
| IAQ | 0..500 index | 0 clean, 500 heavily polluted; adapts to the environment (typically up to four days of history); IAQ 50 = typical good air, 200 = typical polluted |
| Static IAQ | index | unscaled variant |
| CO2 equivalent | ppm | estimated from VOC, not a CO2 measurement |
| Breath VOC equivalent | ppm | estimate |
| Raw temperature, pressure, humidity, gas | °C, Pa, %RH, Ω | pass-through |
| Heat-compensated temperature and humidity | °C, %RH | compensated for heater and device self-heating |
| Gas percentage, compensated gas | % / Ω | |
| Stabilisation status, run-in status | 0 or 1 | 1 = gas element stabilised |
| Gas estimates 1..4, regression estimates 1..4 | 0..1 / value | need a trained configuration from Bosch BME AI-Studio |

Every output carries an **accuracy** value, 0..3. For IAQ: 0 = stabilisation/run-in ongoing, 1 = low, 2 = medium (auto-trimming ongoing), 3 = high. The header says calibration happens automatically after roughly 30 minutes of exposure each to clean and to polluted air. Publish the accuracy together with the IAQ value; low-accuracy IAQ should not be trusted.

### Sample rates

| Constant | Rate | Period | Use |
|---|---|---|---|
| `BSEC_SAMPLE_RATE_ULP` | 0.0033333 Hz | 300 s | ultra low power; wrapper default; self-heating negligible |
| `BSEC_SAMPLE_RATE_LP` | 0.33333 Hz | 3 s | low power; `M5Unit-ENV` default |
| `BSEC_SAMPLE_RATE_CONT` | 1 Hz | 1 s | continuous |
| `BSEC_SAMPLE_RATE_SCAN` | 0.055556 Hz | about 18 s | selectivity (gas classification) scan; `M5Unit-ENV` comments say 1/10.8 s, which disagrees with the BSEC header |
| `BSEC_SAMPLE_RATE_ULP_MEASUREMENT_ON_DEMAND` | 0 | on request | extra T/P/H reading in ULP |

Heater self-heating at LP is compensated by default only for a 1.8 V supply; at 3.3 V the matching configuration file is needed. Suggested temperature offsets in the wrapper: `TEMP_OFFSET_LP` = 1.3255 °C and `TEMP_OFFSET_ULP` = 0.466 °C, measured on a Bosch reference board; re-measure on the real product.

### Configuration files shipped with the library

`bsec2/src/config/` holds ready-made blobs (each with `.config`, `.csv`, `.txt`; blob size up to 1943 bytes):

- `bme688/`: selectivity (`sel`) configurations for 1.8 V or 3.3 V, 3 s or 300 s sample period, 4 or 28 days, plus one regression (`reg`) configuration (`bme688_reg_18v_300s_4d`). The "4d/28d" part is read here as the adaptation history length; the library does not spell it out (inferred). `M5Unit-ENV` uses `bme688_sel_33v_3s_4d` as the ENV Pro default.
- `bme680/`: IAQ configurations (`iaq`) with the same naming.
- `FieldAir_HandSanitizer/`: a sample classification configuration.

IAQ itself needs no configuration file: the Bosch `basic` example subscribes to IAQ, CO2 and VOC outputs without calling `setConfig`.

### State save and restore

- BSEC keeps learned calibration in an internal state. `getState()` returns up to **238 bytes** (`BSEC_MAX_STATE_BLOB_SIZE`); `setState()` restores it. Bosch recommends saving before power-down or reboot and restoring before subscribing.
- The Bosch `basic_config_state` example saves every 360 minutes (four times a day) to EEPROM: byte 0 holds the blob size as a marker, the blob follows. On ESP-IDF this maps to an NVS blob.
- Without a restore, accuracy restarts at 0 after every reboot and the stabilisation, run-in and auto-trimming periods above begin again.
- Library memory: instance buffer 3272 bytes (`BSEC_INSTANCE_SIZE`, heap-allocated by default), a static 4096-byte work buffer in the wrapper. `run()` must be called often; the wrapper extends the 32-bit millisecond counter into a 64-bit timestamp so the counter wrap is handled.

### Licence

- The BSEC algorithm binary (`libalgobsec.a`) is proprietary Bosch Sensortec software under the "License Terms and Conditions for the use of Bosch Sensortec GmbH, Reutlingen, BME688 Software (esp. BME AI-Studio & BSEC 2.x)"; the interface header is marked confidential and the README says use implies accepting that agreement.
- The Arduino wrapper (`bsec2.cpp/.h`), the examples and the `BME68x Sensor library` are BSD-3-Clause. `M5Unit-ENV` is MIT.
- Check the Bosch terms before committing the binary to a public repository or shipping a firmware image that contains it. This is not legal advice.

### Precompiled BSEC binaries by architecture

| Architecture | Binary folder | Note |
|---|---|---|
| ESP32-S3 | `src/esp32s3/` (libalgobsec.a, about 251 KB; size log: text 37043, bss 3888 bytes) | xtensa-esp32s3-elf-gcc (archive built with crosstool-NG esp-2022r1, GCC 11.2.0); **the target of this project** |
| ESP32 | `src/esp32/` | xtensa-esp32-elf-gcc |
| ESP32-S2 | `src/esp32s2/` | |
| ESP32-C3 (RISC-V) | `src/esp32c3/` | the build script uses it for any other RISC-V ESP32 variant |
| ESP8266 | `src/esp8266/` | |
| Cortex-M0+, M3, M4, M4F, M33, M33F | `src/cortex-*` | M4 and M33 are marked untested |

`library.properties` lists `samd, sam, esp8266, esp32, esp32s2, esp32s3, esp32c3, mbed, nrf52`.

### Using BSEC2 from ESP-IDF

The Bosch `basic_idf` example shows the route: PlatformIO with ESP-IDF (package `framework-espidf ~3.50201.0`, which by PlatformIO numbering is ESP-IDF 5.2.x), board `esp32dev`, the `Bsec2` wrapper started through the callback overload `begin(BME68X_I2C_INTF, read_cb, write_cb, delay_us_cb, intf_ptr, millis_cb)` with I2C callbacks supplied by an ESP-IDF I2C component, BME688 at 0x77, and a **fork** of the BME68x library (`luar123/Bosch-BME68x-Library`) that builds without Arduino. The example subscribes to IAQ, raw T/P/H/gas, stabilisation and run-in status, heat-compensated T/H, static IAQ, CO2 equivalent, breath VOC, gas percentage and compensated gas, at LP rate.

### Implications for the redesign

- Keep the legacy keys (`humidity`, `temperature`, `temp_unit`, `pressure`, `altitude`) and add new ones for IAQ, IAQ accuracy, static IAQ, CO2 equivalent, breath VOC and gas resistance. This is a proposal, not legacy behaviour.
- Decide whether temperature and humidity come from raw or heat-compensated BSEC outputs; raw values are biased by the heater.
- Store the BSEC state periodically and on shutdown paths; plan for flash wear (four writes a day is fine).
- Support runtime detection: SHT4x 0x44 + BMP280 0x76 (ENV IV) versus BME688 0x77 (ENV Pro; 0x76 also possible).

## Open questions

- Whether the extra `0x01` byte after the SHT4x command is harmless on all sensor lots.
- BMP280 timings and filter response above are from the datasheet, not local sources; confirm before relying on them.
- Actual I2C address and supply voltage (1.8 V or 3.3 V; decides the BSEC configuration) of the ENV Pro unit on the Grove cable.
- Whether the BMP280 temperature (rather than the SHT40 temperature) was chosen deliberately.
- Whether Bosch terms allow bundling `libalgobsec.a` in this project's repository and releases.
