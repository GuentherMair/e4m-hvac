# Legacy MQTT interface (reference only)

This file records what the legacy firmware does on MQTT today so the rewrite can keep or deliberately drop each behaviour. The interface will be redesigned; do not treat anything here as a requirement.

Key facts: one command topic (`set`, JSON) and five state topics (`settings`, `status`, `environment`, `availability`, debug) under `<base>/<name>/`; nothing except `availability` and `debug/network` is retained; all publishes are QoS 0; `temperature` in `settings` is a JSON string while `roomTemperature` is a JSON number; MQTT connecting blocks the main loop.

Conventions: `<base>` = MQTT topic prefix, `<name>` = friendly name, both from `mqtt.json`. Issue IDs (H-nn) point to `issues.md`. Client library: PubSubClient 2.8. JSON library: ArduinoJson 7 (`JsonDocument` without template argument).

## Topic tree

```text
<base>/<name>/set             command input (subscribed)
<base>/<name>/availability    "online" / "offline"
<base>/<name>/settings        heat pump settings (JSON)
<base>/<name>/status          room temperature, compressor, operating (JSON)
<base>/<name>/environment     M5Stack ENV unit sensor values (JSON)
<base>/<name>/debug/log       received commands, plain text
<base>/<name>/debug/packets   raw CN105 packets as hex (JSON)
<base>/<name>/debug/network   Wi-Fi details (JSON, once per connect)
```

Example with defaults: `mitsubishi2mqtt/HVAC_a1b2c3/settings`.

| Topic suffix | Direction | Retained | QoS | Payload | When |
|---|---|---|---|---|---|
| `set` | device subscribes | n/a | 0 (subscription) | JSON object | any time |
| `availability` | device publishes | yes | publish 0, last will 1 | text `online` / `offline` | `online` after each successful connect; `offline` is the last will |
| `settings` | device publishes | no | 0 | JSON | see "Publish cadence" |
| `status` | device publishes | no | 0 | JSON | see "Publish cadence" |
| `environment` | device publishes | no | 0 | JSON | every 30 s |
| `debug/log` | device publishes | no | 0 | plain text | per received `set` message, only if MQTT debug is on |
| `debug/packets` | device publishes | no | 0 | JSON | per CN105 packet, only if packet debug is on |
| `debug/network` | device publishes | yes | 0 | JSON | after each connect, only if MQTT debug is on |

PubSubClient can publish only at QoS 0 (the retain flag is the only option). A last will can use QoS 1.

Debug switches: `debug/log` and `debug/network` need MQTT debug (`debug_mode_mqtt`), `debug/packets` needs packet debug (`debug_mode_packets`). Both are off by default. The web "Others" page saves each as `"ON"` or `"OFF"` in `others.json`, and boot enables a switch only for the exact string `"ON"`. MQTT debug can also be switched at run time with the `debug` command key (RAM only); packet debug cannot.

## How topics are built and configured

Topic strings are concatenated once in `initMqtt()`: `<base> + "/" + <name> + "/" + suffix`. No escaping or validation of `<base>` or `<name>` (H-33).

`mqtt.json` (max 1024 bytes), written by the web form:

| JSON key | Web field | Default | Notes |
|---|---|---|---|
| `mqtt_topic` | `mt` | `mitsubishi2mqtt` (when the key is absent) | An empty string saved from the form overrides the default and gives topics starting with `/` |
| `mqtt_fn` | `fn` | the hostname (default `HVAC_` + hex of the last three MAC bytes, or the configured hostname) | An empty saved value gives `//` in topics |
| `mqtt_server` | `mh` | none | Host name or IP, plain TCP, no TLS |
| `mqtt_port` | `ml` | `1883` when saved empty | stored as a string, converted with `atoi` (garbage becomes port 0) |
| `mqtt_username` | `mu` | empty | always sent, even when empty |
| `mqtt_password` | `mp` | empty | always sent, even when empty |

MQTT is active only if `mqtt.json` exists and loads (`has_mqtt_config`). If the file is missing the firmware never opens a socket. If the file exists with an empty server, it retries forever.

MQTT client ID = hostname. The client connects with clean session = 1.

## Payload schemas

### `settings`

```json
{"power":"ON","mode":"COOL","temperature":"22","vane":"AUTO","wideVane":"|","fan":"2"}
```

| Key | JSON type | Values |
|---|---|---|
| `power` | string, or `null` before the first unit reply | `ON`, `OFF` |
| `mode` | string or `null` | `HEAT`, `DRY`, `COOL`, `FAN`, `AUTO` |
| `temperature` | string (not a number) | whole number in the configured unit, `"0"` (C) or `"32"` (F) before the first reply |
| `vane` | string or `null` | `AUTO`, `1` to `5`, `SWING` |
| `wideVane` | string or `null` | `<<`, `<`, `\|`, `>`, `>>`, `<>`, `SWING` |
| `fan` | string or `null` | `AUTO`, `QUIET`, `1` to `4` |

Key order is as shown. `temperature` is `String(int(convert(setpoint)))`: the setpoint is converted to the display unit, then truncated, so 22.5 C is `"22"` (H-26). The command key for the wide vane is `widevane` (lower case); the state key is `wideVane` (H-27). `iSee`, timers and wanted values are not published. Maximum payload size is 96 bytes.

### `status`

```json
{"roomTemperature":22.5,"compressorFrequency":30,"operating":true}
```

| Key | JSON type | Notes |
|---|---|---|
| `roomTemperature` | number | in the configured unit; in F it is a whole number but still formatted as a float (for example `73.0`); `0.0` (C) or `32.0` (F) before the first reply |
| `compressorFrequency` | integer | raw byte from the unit |
| `operating` | boolean | |

### `environment`

```json
{"humidity":45.2,"temperature":21.3,"temp_unit":"C","pressure":101325.0,"altitude":12.3}
```

| Key | JSON type | Source and unit |
|---|---|---|
| `humidity` | number | SHT4x, percent relative humidity |
| `temperature` | number | BMP280, converted to the configured unit (whole degrees in F) |
| `temp_unit` | string | `C` or `F` |
| `pressure` | number | BMP280, pascals (the status page divides by 100 to show hPa) |
| `altitude` | number | BMP280 driver, metres: `44330 x (1 - (p_hPa / 1013.25)^0.1903)` with a fixed sea-level pressure of 1013.25 hPa; the configured device height is not used |

Missing sensors leave their values at `0.0` and the topic is still published (H-35). The sensor values are refreshed every 5 s and published every 30 s regardless of MQTT state; the publish is a no-op while disconnected.

### `availability`

Plain text, not JSON: `online` (retained, published after each successful connect) or `offline` (retained last will). It reflects only the MQTT link, not the connection to the heat pump (H-37).

### `debug/packets`

```json
{"packetRecv":"fc 62 01 30 10 02 00 00 01 03 09 03 00 00 00 03 00 00 00 00 00 48 "}
```

The key is `packetSent` or `packetRecv`. The value is every byte as two lower-case hex digits followed by a space (trailing space included). Sent packets use their real length (8 or 22 bytes); received packets always show 22 bytes, with uninitialised data after the end of shorter packets (H-30). Every sent packet is reported; a received packet only if its checksum is valid. Payload is 83 bytes for 22-byte packets.

### `debug/log`

Plain text: `Received a MQTT callback message '<raw payload>' on '<topic>'`. Published only when MQTT debug is on and the payload parsed as JSON. Intended text for malformed JSON: `Could not deserialize the JSON message received on subscribed topic: <topic>`; the legacy code that builds it writes into a string literal and crashes (defect, H-04).

### `debug/network`

```json
{"SSID":"MyWifi","Hostname":"HVAC_a1b2c3","IP":"192.168.1.50","Netmask":"255.255.255.0","MACAddress":"AA:BB:CC:DD:EE:FF"}
```

All values are strings. `SSID` is the configured Wi-Fi SSID. Retained. Published only when MQTT debug is on at connect time.

## Commands on `<base>/<name>/set`

The payload is a JSON object. Several keys may be combined. The topic is not checked (only one topic is subscribed).

```json
{"power":"ON","mode":"COOL","temperature":22,"fan":"2","vane":"AUTO","widevane":"|"}
```

### Processing order

1. Copy the payload and parse it. Parse errors are ignored (an empty document results), except as described in step 3.
2. Write a log line to serial and WebSerial.
3. If MQTT debug is on: on a parse error publish the error text to `debug/log` and stop (this path crashes, H-04); otherwise publish the log line.
4. Key `reboot`.
5. Key `debug`.
6. Keys `power`, `mode`, `temperature`, `fan`, `vane`, `widevane`, in this order.
7. Publish `settings` (current values, not the new ones).

### Keys

| Key | Expected JSON type | Handling |
|---|---|---|
| `reboot` | any, only presence counts | restarts the ESP32 immediately, before all other keys; `{"reboot":false}` also reboots (H-16) |
| `debug` | string | exact `"ON"` (case-sensitive) turns MQTT debug on; any other value, including `"on"` and `true`, turns it off; RAM only, not saved; the handler then returns, so other keys are ignored and no `settings` publish happens (H-36) |
| `power` | string | `ON` / `OFF`, case-insensitive; other strings become `OFF` (H-03) |
| `mode` | string | `HEAT` `DRY` `COOL` `FAN` `AUTO`; other strings become `HEAT` |
| `temperature` | number, or numeric string | value in the configured unit; converted to C without rounding; must be between `hp_min_temp` and `hp_max_temp` inclusive, otherwise the handler returns at once (remaining keys skipped, no publish, H-15); non-numeric becomes 0 and is rejected; then stored by the library (rounding in `hvac-control-model.md`) |
| `fan` | string | `AUTO` `QUIET` `1` `2` `3` `4`; other strings become `AUTO`; a JSON number such as `2` is not a string and crashes the firmware (H-02) |
| `vane` | string | `AUTO` `1` to `5` `SWING`; other strings become `AUTO`; JSON numbers crash |
| `widevane` | string | `<<` `<` `\|` `>` `>>` `<>` `SWING`; other strings become `<<`; the key `wideVane` (camel case) is ignored because key matching is case-sensitive |

Other behaviour:

- Unknown keys are ignored. Duplicate keys: the last one wins (ArduinoJson).
- A non-JSON or non-object payload does nothing except trigger the final `settings` publish.
- No acknowledgement or error topic exists; the only feedback is the later `settings` publish when the unit reports the change.
- The `set` topic is subscribed without any filter on the retained flag (PubSubClient does not expose it), so a retained message is replayed on every connect. A retained `{"reboot":1}` causes a reboot loop (H-16).
- A `power`/`mode` command is applied even if the same message later aborts on an out-of-range `temperature`.
- Payload buffer: the whole MQTT packet must fit 256 bytes, so the payload is limited to about 250 bytes minus the topic length. Larger messages are dropped without calling the callback.

## Availability and last will

On connect the firmware passes: client ID = hostname, user and password (always), last will topic `<base>/<name>/availability`, will QoS 1, will retained, will message `offline`, clean session on. After a successful connect it subscribes to `set` (QoS 0) and publishes `online` retained to the same topic.

The broker publishes `offline` when it detects a dead connection: with a keepalive of 15 s that is after about 22.5 s without traffic (1.5 times the keepalive, broker-dependent). A controlled reboot (`reboot` key, web reboot, firmware upgrade) sends no MQTT DISCONNECT, so the broker publishes `offline` when it notices the dead connection, up to about 22.5 s later.

## Connect and retry behaviour

`setup()` calls `initMqtt()` once: build topics, `setServer(host, atoi(port))`, set the callback, then `mqttConnect()` (blocking). The heat pump is initialised afterwards.

`loop()` runs this on every pass when `mqtt.json` exists:

| Client state | Action |
|---|---|
| less than 0 (disconnected -1, connection lost -3, connect failed -2, timeout -4) | if `last_mqtt_retry` is 0 or more than 1000 ms old, run `mqttConnect()` |
| greater than 0 (broker refused: protocol 1, client ID 2, unavailable 3, bad credentials 4, unauthorised 5) | do nothing, forever; no retry until reboot (H-22) |
| 0 (connected) | call the throttled `status` publisher, then `mqtt_client.loop()` |

`mqttConnect()` loops while not connected:

1. Call `connect()` (TCP connect, send CONNECT, wait for CONNACK).
2. State below 0: wait 10 ms and retry; after 6 failed attempts in a row set `last_mqtt_retry = now` and return.
3. State above 0: return.
4. State 0: subscribe, publish `online`, optionally publish `debug/network`.

Everything runs on the main loop and blocks it. Per attempt the time is the TCP connect time (DNS plus connect timeout, platform-defined, not verified) plus up to 15 s waiting for the CONNACK. A silent or unreachable broker can block the loop for tens of seconds per cycle, which starves the heat pump polling and can trigger an HVAC reconnect (H-05). A broker that actively refuses TCP fails in milliseconds, so retries are about once per second. If Wi-Fi stays down for more than 5 minutes the whole device reboots (`esp4mitsubishi.ino`, outside this document).

## Publish cadence and throttling

| Item | Trigger | Rate limit |
|---|---|---|
| `settings` | (a) the library reports that the unit's settings changed (any compared field, including iSee), (b) end of every `set` message that is not `debug` and was not aborted by an out-of-range `temperature`, (c) once after the boot-time HVAC connect attempt, (d) end of every web `/cc` request that changed something | none, no de-duplication; not republished after an MQTT reconnect (H-17) |
| `status` | main loop on every pass while connected, plus library callbacks (room temperature change, operating change, timers change) | one publish per 30 s at most (`MQTT_STATUS_UPDATE_INTERVAL_MS`); all values every time; in practice a 30 s heartbeat |
| `status`, first | once after the boot-time HVAC connect attempt | not throttled (H-19) |
| `environment` | every 30 s | none; first publish on the first loop pass |
| `availability` | after each connect | |
| `debug/packets` | each CN105 packet when packet debug is on (about one sent and one received packet every 2 s) | none |

Throttle details (`hpStatusChanged`):

- One shared timestamp. If less than 30 s have passed since the last attempt the update is dropped, not queued. Fast `operating` flips are lost (H-18).
- The timestamp is also refreshed when the publish fails because MQTT is down.
- The timestamp starts at boot, so the first throttled `status` appears about 30 s after boot (plus the unthrottled boot-time publish).
- The library refreshes room temperature, status and timers once per 12 s at best, so the 30 s limit dominates.

Initial values: the boot-time `settings` and `status` publishes run right after the blocking connect and before any unit reply may exist, so they can contain `null` strings, `"0"` (or `"32"` in F) and room temperature `0` (H-19).

Settings echo: after a `set` message the immediate `settings` publish contains the unit's current values, not the new ones. The new values appear about 3 to 6 s later (H-17).

## PubSubClient defaults and consequences

| Setting | Value (legacy never changes it) | Consequence |
|---|---|---|
| Protocol | MQTT 3.1.1 | |
| Packet buffer | 256 bytes (`MQTT_MAX_PACKET_SIZE`) | Outgoing publish needs `7 + len(topic) + len(payload) <= 256`, else it silently returns false and legacy ignores it (H-33). With a 96-byte `settings` payload the topic may not exceed 153 characters. Incoming messages above the limit are dropped. The CONNECT packet (client ID, will topic, user, password) must also fit, otherwise `connect()` fails without updating `state()`. |
| Keepalive | 15 s | PINGREQ after 15 s of inactivity; broker drops the client after about 22.5 s of silence, so a main-loop stall longer than that kills the session and triggers the last will |
| Socket timeout | 15 s | `connect()` waits up to 15 s for CONNACK; partial packet reads wait up to 15 s per byte; both block `loop()` |
| Publish QoS | 0 only | no delivery guarantee |
| Subscribe QoS | 0 (legacy) | |
| Clean session | on | the broker keeps no state; resubscribe on every connect (legacy does) |
| Server address | `setServer(const char*)` stores the pointer without copying | safe only because the host string is a never-modified global |
| Callback | called from inside `loop()` on the main task; payload is not NUL terminated | |
| Transport | plain `WiFiClient`, no TLS | credentials and commands travel in clear text (H-24) |

## Open questions

- TCP connect timeout of `WiFiClient` on the target Arduino-ESP32 version is not in the sources, so worst-case blocking time cannot be stated precisely.
- Exact text format of floats (`22.0` versus `22`) comes from ArduinoJson and was not verified on a device.
- Whether numeric strings such as `"22"` are accepted for `temperature` relies on ArduinoJson string-to-number conversion; it was not verified on a device.
- The installed local ArduinoJson (`~/Documents/Arduino/libraries`) is 6.19.4, but the code uses the version 7 API (`JsonDocument` without template argument); the real build library was not seen, so all ArduinoJson behaviour here (float text, string-to-number conversion, duplicate keys) is assumed from version 7.
- The hostname hex formatting (case and padding of the MAC-derived suffix) was not verified.
