# Changelog

Notable changes to the e4m-hvac firmware (called esp4mitsubishi up to 1.0.1),
newest first. Each version matches its git tag (`v1.1.1`) and `PROJECT_VER` in
`CMakeLists.txt`.

## 1.2.0 – 2026-12-18

**Build change:** the generic components, the web core and most tools now come
from the repository `e4x-modules`, a git submodule shared with the other
firmwares. After a pull run `git submodule update --init` once.

- MQTT over TLS (Setup → MQTT → TLS). The broker's certificate is always
  checked, name included: against the CA certificate pasted or uploaded on the
  same page, or against the public certification authorities. Off by default,
  existing settings stay as they are. The port follows the switch between 1883
  and 8883 as long as it is one of the two.
- REST: `tls` in `/api/config/mqtt`, new `/api/config/mqtt/ca`.
- **Set the sensor publish interval again** if you had changed it: it moved
  from the MQTT to the Sensor page, where it is called "MQTT update interval",
  and the old value is not taken over. After the update it is 30 s. In REST,
  `mqtt.env_interval_s` is now `env.interval_s`.
- **Downgrade:** once the MQTT or Sensor settings have been saved with this
  version, 1.1.1 cannot read them and shows its defaults for that group.
- MQTT topics, payloads and Home Assistant entities are unchanged.
- The upload refuses images built for another chip than the ESP32-S3.

## 1.1.1 – 2026-12-10

**Behaviour change:** the clock is now 24-hour in every language. Before, it
followed the UI language (AM/PM in English). Setup → Device → Time format
switches it.

- 12h/24h time format setting; the `net` settings move to version 4.
- Date and time under every page, not only on the control page, with the
  firmware version at the end of the same line.
- A home button at the top right of every setup page.
- Sign out moved from the setup menu to the home screen.

## 1.1.0 – 2026-12-09

**Behaviour change:** humidity no longer switches `ventilate` unless you set
up an outdoor source or the winter months (Setup → Sensor → Outdoor). Until
then only IAQ raises the flag, and builds without IAQ never raise it. Existing
settings keep their values; the new ones start at these defaults.

- Outdoor temperature input, optional, from an MQTT topic or a REST call
  (`http` or `https`). The value is read from a JSON path (default
  `.temperature`) in °C, or °F when the unit setting is Fahrenheit.
- With an outdoor source, humidity switches `ventilate` only while the value is
  fresh and below the room's dew point. The limit is the room humidity at which
  the coldest wall reaches 80 % (mould), set by the new wall warmth setting.
  A missing or stale value leaves IAQ as the only trigger.
- Without an outdoor source, "winter months" (from, until, inclusive, wrapping
  over New Year) let humidity switch `ventilate` with the usual thresholds.
  Warmer or colder spells than the months suggest are not handled.
- Time zone: UTC offset in 15-minute steps plus a daylight-saving rule (EU, US,
  AU, NZ), under Setup → Device. The front page shows the date and time of the
  unit once the time server has answered, and the outdoor temperature when
  there is one. `GET /api/state` gains `sys.time` and `env.outdoor`.
- The web UI has a new selection field and shows only the outdoor fields that
  fit the chosen source. All 30 languages have the 23 new texts of this release
  (machine translated, like the rest).
- Setup → Sensor groups Ventilate, Humidify and Outdoor in three tabs, each
  with its icon. The arrow keys, Home and End move between tabs. A value that
  is invalid or rejected in a tab that is not showing brings that tab forward.
  The Outdoor tab shows the last outdoor value, read-only and live, in the
  unit's temperature scale; a dash means the value is missing or older than
  the max age.
- New switch "State without login" in Setup → Device (`net.public_state`, off
  by default): while on, `GET /api/state` answers without a login from the
  station side, so a controller such as a ventilation unit can read
  `env.ventilate` and `env.humidify` directly. Only that read opens: the event
  stream, logs, settings and every change still need a session, and so does
  the setup access point. Stored `net` settings from earlier versions load
  with the switch off.
- Dropdowns are drawn at the same height as the text and number inputs
  (they were shorter); the arrow is now drawn by the page, so browsers that
  ignore the height of a native select look the same.
- The Ventilate tab greys out the humidity thresholds and says why while
  humidity cannot switch `ventilate`: no outdoor source or winter months, no
  fresh outdoor value, outdoor temperature above the room's dew point, outside
  the winter months, or clock not set. The thresholds stay editable. The
  device reports the reason as `env.vent_rh` in `GET /api/state` and on the SSE
  `env` event.
- Settings groups `env` (v2 → v3) and `net` (v1 → v3) grow new fields and load
  older stored values unchanged; REST, the web UI and the mock server follow
  `docs/spec/settings.md` and `rest-api.md`.
- The REST poller task, with its 8 KB stack, exists only while the REST source
  is selected: it is created at boot or by a settings change and ends itself
  when the source is switched off. Without REST that leaves 150.3 KB of free
  heap 75 s after boot, 9.9 KB more than with the idle task.
- mbedTLS record buffers and certificates are freed after each handshake. An
  HTTPS poll dips the free heap to 112.3 KB for the handshake, then 139.5 KB
  stay free with the source selected (150.2 KB without it). The poller's stack
  never used 4552 of 8192 B (one server measured).
- Event bus: the four latest-value events (`HVAC_SETTINGS`, `HVAC_STATUS`,
  `SENSOR_READING`, `NET_RSSI`) no longer allocate heap or fill the queue: the
  bus keeps the newest value and queues one notification. The queue shrinks
  from 64 to 16 events, the `app_evt` stack grows from 4096 to 4608 B (the
  slow-handler warning path needs it), and the health log shows `queue peak`,
  `payload peak` and `coalesced`. Net RAM gain: about 0.1 KB. Measured on a
  board without a heat pump; see `docs/spec/toolchain.md` "Event bus sizing".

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
