# e4m-hvac

Firmware for an M5Stack Atom S3 Lite that plugs into the CN105 port of a
Mitsubishi Electric heat pump. You control the heat pump from a built-in web
UI, over MQTT or from Home Assistant.

With an M5Stack ENV sensor attached, it also reports room climate and air
quality. It raises two flags, `ventilate` and `humidify`, that other devices
such as fresh-air units or humidifiers can follow over MQTT.

> **Warning: no warranty.** This project comes with no warranty whatsoever.
> Opening the heat pump and adding this circuit may void the Mitsubishi
> Electric warranty. Anyone who builds or uses it does so at their own risk and
> under their own responsibility.

## Features

- **Heat pump control**: power, mode (auto, cool, dry, fan, heat), set point,
  fan speed (auto, quiet, 1–4), vertical and horizontal vanes including swing.
  It reports the room temperature at the indoor unit, whether the unit is
  working toward the set point, and the compressor frequency.
- **Remote room temperature**: send the heat pump a temperature from another
  sensor over MQTT. Without new values it falls back to its own sensor after a
  timeout.
- **Room climate**: temperature, humidity, air pressure, dew point and absolute
  humidity. The ENV Pro (BME688) adds gas resistance and an indoor air quality
  index (IAQ) computed by Bosch BSEC2.
- **Ventilate and humidify flags**: hysteresis plus a hold time (15 minutes by
  default), so the devices that follow a flag don't switch on and off rapidly.
- **MQTT with Home Assistant discovery**: retained JSON state, commands with a
  result message, 23 entities that appear in Home Assistant automatically. The
  connection can be encrypted (TLS).
- **Web UI**: made for phones, dark or light theme, live updates (also of
  changes made over MQTT or with the remote), in one of 30 languages chosen at
  build time.
- **Updates over the air**: upload a new image in the web UI. An image that
  doesn't run stably for 60 seconds is rolled back automatically.
- **No default password**: you set the admin password during first setup,
  which is only possible within 10 minutes of power-on or after a button press.

> **Warning:** The web UI (HTTP) is not encrypted, and MQTT only if you switch
> TLS on. Keep the unit on a network you trust.

### Default flag thresholds

| Flag | Turns on when | Turns off when |
|---|---|---|
| `ventilate` | IAQ ≥ 150, or humidity ≥ 60 % (see below) | IAQ ≤ 100 and humidity ≤ 53 % (or humidity not counted) |
| `humidify` | humidity ≤ 37 % | humidity ≥ 44 % |

A flag switches only after its condition has held for the hold time, and then
stays in its new state for at least that long. Builds without IAQ use humidity
only. All values are editable under Setup → Sensor; `CHANGELOG.md` explains
the choice of defaults.

### When humidity may switch `ventilate`

Humidity only matters in cold weather, when it can condense on outer walls.
Air quality (IAQ) switches `ventilate` at any time. Humidity does so only as
follows, set under Setup → Sensor → Outdoor tab:

| Outdoor source | Humidity switches `ventilate` |
|---|---|
| MQTT topic or REST URL | while the outdoor value is fresh and colder than the room's dew point; the limit follows from both temperatures and the wall warmth setting |
| None, winter months set | in the chosen winter months, with the thresholds above |
| None, winter months off (default) | never |

The REST source accepts `http` and `https` and reads the temperature from a
JSON path (default `.temperature`). Both sources use °F when the unit setting
is Fahrenheit, otherwise °C. The winter months are a calendar guess: a warm
spell inside them still counts, a cold spell outside them does not.

Setup → Device sets the UTC offset in 15-minute steps and the
daylight-saving rule (EU, US, AU, NZ). The front page then shows the date and
time of the unit once the time server has answered.

## Hardware

| Part | Connection |
|---|---|
| M5Stack Atom S3 Lite (ESP32-S3, 8 MB flash) | – |
| Heat pump, CN105 connector | Grove port A: GPIO1 = TX, GPIO2 = RX (UART 2400 baud, 8E1) |
| M5Stack ENV Pro (BME688) or ENV IV (SHT40 + BMP280), optional | I2C: GPIO38 = SDA, GPIO39 = SCL |
| Status LED, button | built in (GPIO35, GPIO41) |

### Wire the heat pump cable

![Wiring from the Atom S3 Lite Grove port to the CN105 connector](docs/wiring-cn105.svg)

The heat pump powers the Atom S3 Lite through CN105 pin 3 (5 V), and the
board's own regulator makes 3.3 V. Unlike the demo circuit of
[SwiCago/HeatPump](https://github.com/SwiCago/HeatPump), this needs no
regulator and no resistors. The firmware turns on the internal pull-up on
GPIO2: without it the line floats and the heat pump never answers.

| Part | Example (Conrad item no.) |
|---|---|
| Seeed Studio Grove Universal 4 Pin Buckled cable, 20 cm; one cable makes two leads | 1369540 |
| JST PAP-05V-S housing, 5 pins | 1426227 |
| JST SPHD-002T-P0.5 crimp contacts, 4 per lead | 1426240 |

> **Warning:** Never plug a USB cable into the Atom S3 Lite while the lead is
> connected to the heat pump: the board would be fed from USB and from the
> heat pump at the same time. This should never come up anyway, because the
> heat pump must be disconnected from mains power before you open its enclosure
> to connect the Atom S3 Lite. Flash and set up the board over USB first, and
> update it over the air afterwards.

1. Cut the Grove cable in half; each half keeps one Grove plug.
2. Crimp a contact onto each of the four wires.
3. Push them into the housing in cable order: yellow into pin 5, white into
   pin 4, red into pin 3, black into pin 2. Pin 1 (12 V) stays empty.

The colours are those of a Seeed cable. M5Stack's own cables swap yellow and
white, so go by position: the wire next to red is GPIO2 and goes to pin 4.

## Build and flash

You need:

- PlatformIO Core (tested with 6.1.19) and Python 3
- Internet access for the first build: PlatformIO downloads ESP-IDF, and the
  build downloads Bosch's BME68x driver and BSEC2 library

The parts shared with other firmwares are a git submodule. Get it once:

```bash
git submodule update --init
```

```bash
pio run -e atoms3
pio run -e atoms3 -t upload --upload-port <PORT>
```

`<PORT>` is the unit's USB serial port, for example `/dev/cu.usbmodem1101` on
macOS. If the upload doesn't start, hold the reset button for about 2 seconds
until the green LED lights up, then retry.

Pick the environment that matches your sensor:

| Environment | Sensor | Air quality (IAQ) |
|---|---|---|
| `atoms3` | ENV Pro (BME688) | yes, via BSEC2 |
| `atoms3-nobsec` | ENV Pro (BME688) | no, raw gas resistance only |
| `atoms3-env4` | ENV IV (SHT40 + BMP280) | no |

BSEC2 is proprietary Bosch software. The `atoms3` build downloads it into
`vendor/` (never committed); using it means accepting Bosch's licence in
`vendor/bsec2/LICENSE.md`.

The web UI language is set by `custom_ui_lang` in `platformio.ini` (default
`en`; codes as in `web/i18n/`). Translations other than English are
machine-generated and not reviewed by native speakers.

To run all host and web tests and build the three environments above, run
`tools/check.sh`.

## First setup

1. Power the unit. Without an admin password it opens the setup Wi-Fi
   `HVAC-<XXXXXX>` for 10 minutes.
2. Join that Wi-Fi. Its password is the unit's MAC address as 12 lowercase hex
   digits without colons. The USB serial console prints it at boot, for example
   `mac: 24:58:7c:aa:bb:cc` gives `24587caabbcc`.
3. The setup page opens by itself. If it doesn't, browse to
   `http://192.168.4.1`.
4. Choose your Wi-Fi network and enter its password, a device name and an admin
   password (8–64 characters), then save.
5. The unit joins your network. Open `http://<HOSTNAME>.local` and sign in with
   the admin password.
6. Under Setup → MQTT, enter your broker. The base topic defaults to
   `e4m/<HOSTNAME>`, and Home Assistant discovery is on. For an encrypted
   connection switch on TLS and, if your broker's certificate comes from your
   own CA, paste or upload that CA certificate on the same page. Enter the
   broker by a name (or IP address) that its certificate contains.

`<XXXXXX>` is the end of the MAC address; `<HOSTNAME>` is the device name you
chose (default `hvac-<XXXXXX>` in lower case).

The button opens setup again: hold it for 3 seconds to start a new 10-minute
setup window. Holding it for 10 seconds erases all settings (factory reset).

## Use MQTT

Send a command and watch the result:

```bash
mosquitto_pub -h <BROKER> -t e4m/<HOSTNAME>/hvac/set \
  -m '{"power":"on","mode":"heat","setpoint":21}'
mosquitto_sub -h <BROKER> -t 'e4m/<HOSTNAME>/hvac/#' -v
```

`<BROKER>` is your MQTT broker's address; add `-u` and `-P` if it needs a
login. The heat pump state looks like this:

```json
{"link":true,"power":"on","mode":"heat","setpoint":21.0,"fan":"auto",
 "vane":"auto","wide_vane":"c","isee":false,"room_temp":19.5,
 "operating":true,"compressor_hz":30,"remote_active":false}
```

| Topic (below the base topic) | Direction | Content |
|---|---|---|
| `hvac/state` | published, retained | heat pump state |
| `hvac/set` | subscribed | any of `power`, `mode`, `setpoint`, `fan`, `vane`, `wide_vane` |
| `hvac/result` | published | outcome of each command |
| `hvac/remote_temp` | subscribed | room temperature from another sensor (10–41 °C), empty to clear |
| `env/state` | published, retained | sensor readings and the two flags |
| `availability` | published, retained | `online` or `offline` |
| `sys/state`, `sys/set` | published, subscribed | device info; reboot and debug switches |

`env/state` is a versioned contract for other controllers; its fields are
listed in `docs/spec/mqtt.md`.

## Update the firmware

1. Build the image as above; it is written to `.pio/build/<ENV>/firmware.bin`.
2. In the web UI, open Setup → Service, choose the file and select Upload.
3. The unit restarts with the new version, shown at the top of the Service page.

Once the board is connected to the heat pump, update it only this way, never
over USB (see the warning under "Wire the heat pump cable"). It also keeps the
air quality calibration: a planned restart saves it, while a power loss can
lose up to 4 hours of it.

## Documentation

- `docs/README.md`: index of the design specs (`docs/spec/`) and of the notes
  on the legacy firmware
- `e4x-modules/docs/`: the shared modules, MQTT over TLS
- `CHANGELOG.md`: changes per release

## Licence

LGPL-2.1-or-later, see `LICENSE` and `COPYRIGHT`. This is a clean-room rewrite
of "ESP for Mitsubishi", itself an adaption of mitsubishi2mqtt. Bosch BSEC2 and
the BME68x driver are not part of this repository; the build fetches them under
their own licences.

Mitsubishi Electric is a trademark of its owner. This project is not affiliated
with or endorsed by Mitsubishi Electric.

## Screenshots

| Control | Setup | Unit settings |
|---|---|---|
| ![Heat pump control with room and outdoor climate readings](docs/screenshots/control.jpg) | ![Setup menu](docs/screenshots/setup.jpg) | ![Unit settings](docs/screenshots/unit.jpg) |

| Sensor settings | Service |
|---|---|
| ![Sensor settings with the Ventilate, Humidify and Outdoor tabs](docs/screenshots/sensor.jpg) | ![Firmware update, reboot, debug switches and live log](docs/screenshots/service.jpg) |
