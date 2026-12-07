# Changelog

Notable changes to the e4m-hvac firmware (called esp4mitsubishi up to 1.0.1),
newest first. Each version matches its git tag (`v1.0.2`) and `PROJECT_VER` in
`CMakeLists.txt`.

## 1.0.2 – 2026-12-07

- The project is now called e4m-hvac. MQTT topics, settings and the web UI
  stay the same, and units on 1.0.1 accept the update over the air.
- Home Assistant shows `e4m-hvac` as the device manufacturer.
- New `README.md`: what the firmware does, how to build, set up and update it,
  the MQTT topics, and screenshots of the web UI. It also shows how to wire
  the Atom S3 Lite to CN105 (`docs/wiring-cn105.svg`, with parts list), warns
  against USB while the lead is connected, and states that there is no
  warranty.
- `LICENSE` holds the full LGPL-2.1 text.

## 1.0.1 – 2026-12-07

New humidity defaults for the `ventilate` and `humidify` flags, and a
15-minute hold time in both directions. The air quality (IAQ) thresholds are
unchanged.

| `env` setting | 1.0.0 | 1.0.1 |
|---|---|---|
| `vent_rh_on` | 65 % | 60 % |
| `vent_rh_off` | 60 % | 53 % |
| `humid_rh_on` | 40 % | 37 % |
| `humid_rh_off` | 48 % | 44 % |
| `demand_dwell_s` | 300 s | 900 s |

### Apply the new values on existing devices

These are defaults: a device that has saved its `env` settings, for example
the altitude or the temperature offset, keeps its stored thresholds after the
update. To use the new values there:

1. Open the web UI and go to **Setup → Sensor**.
2. Enter the values from the table under **Ventilate**, **Humidify** and
   **Hold time (s)**, then save.

The `ventilate` and `humidify` flags on `<base>/env/state` then follow the new
thresholds from the next reading.

### How the 15-minute hold time works

A flag switches only after its condition held on every reading for 15 minutes
(`demand_dwell_s`). The way back is timed from the switch, so each state also
lasts at least 15 minutes. Devices that follow a flag can't short-cycle.

### Why ventilation starts at 60 %

60 % is the upper limit given by both the US EPA (Environmental Protection
Agency) and the German UBA (Umweltbundesamt). The band is widened by lowering
the off point to 53 % instead of raising the on point.

With the 15-minute hold time a room can sit just above 60 % for a while before
the fan starts. That is acceptable, because the UBA warns against exceeding
60 % over a long period, not against brief peaks.

### Why the humidifier stops at 44 %

Each run lasts at least 15 minutes, so humidity goes a point or two past the
off point. Add the sensor's ±3 % error and the real value at the top can be
around 49 %. That still stays under 50 %, where the strictest category of
EN 16798-1 (the European standard for indoor climate design) starts
dehumidifying and the EPA's ideal range ends. With an off point of 45–46 %,
humidity would regularly go over 50 %.

### Why the humidifier starts at 37 %

The 15-minute hold time lets humidity fall a bit below the on point before
anything happens, so real lows may be around 34–35 %. That is still
comfortably above the 30 % floor used by the EPA, EN 16798-1 and Health Canada.

### Why the two bands stay apart

The humidifier stops at 44 % and ventilation stops at 53 %, 9 points apart.
Ventilation starts at 60 %, 16 points above where the humidifier stops. In
winter, the drier air that ventilation brings in won't switch the humidifier
on soon after.

## 1.0.0 – 2026-12-06

First release of the ESP-IDF rewrite for the M5Stack Atom S3 Lite: a bridge
between a Mitsubishi heat pump (CN105 port) and MQTT with Home Assistant
discovery, a web UI with OTA updates, and the M5Stack ENV Pro (BME688 with air
quality) or ENV IV environment sensor.
