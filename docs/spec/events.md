# Target design: event catalogue

All inter-component communication. The events every firmware has are defined in
`e4x-modules/components/app_events` (`e4m/events.hpp`), those of this one in
`components/product` (`e4m/product_events.hpp`). Payloads are POD, <= 96 bytes, trivially copyable
(`esp_event` copies them). Larger data travels via snapshots or `logbus`.

Naming: base `E4M_<DOMAIN>_EVENT`, id `<DOMAIN>_<WHAT>`.

## SYS
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `SYS_BOOT_DONE` | - | main (retried until the queue accepts it) | sensors, hvac (say presence/link/last values again for late subscribers); ota does NOT depend on it |
| `SYS_REBOOT_REQ` | `reason` enum | api, mqtt, button | system |
| `SYS_FACTORY_RESET_REQ` | `reason` | api, button | system |
| `SYS_CONFIG_CHANGED` | `group` enum (net, mqtt, unit, env, auth) | settings | owners of that group |
| `SYS_OTA_STATE` | `state`, `percent` | ota | api (SSE), led |
| `SYS_SETUP_MODE` | `active`, `expires_at_us` | net | api, led |
| `SYS_TIME_SYNCED` | `epoch_s` | net glue (SNTP) | mqtt, api, snapshot |
| `SYS_REBOOTING` | `reason`, `delay_ms` | system glue, whenever a request changed the schedule (REST, OTA, MQTT, button; coalesced duplicates stay silent) | sensors (save BSEC state, not for `factory_reset`), mqtt (publish `offline`), api (close SSE) |
| `SYS_FACTORY_RESET_FAILED` | - | system glue, when the erase failed 3 times and the deep NVS erase failed too: no reboot follows | led (latched Error) |

## NET
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `NET_STA_UP` | ip4, rssi | net | mqtt, mdns, led, snapshot |
| `NET_STA_DOWN` | `reason` enum | net | mqtt, led |
| `NET_AP_UP` / `NET_AP_DOWN` | - | net | led, api |
| `NET_RSSI` | rssi (changes >= 5 dB, <= 1/10 s) | net | snapshot, api |

## HVAC (facts reported by the unit)
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `HVAC_LINK` | `connected` bool | hvac | mqtt, api, led, snapshot |
| `HVAC_SETTINGS` | `Settings` (power, mode, setpoint_c, fan, vane, wide_vane) | hvac | mqtt, api, snapshot |
| `HVAC_STATUS` | `Status` (room_temp_c, operating, compressor_hz) | hvac | mqtt (throttled), api, snapshot |
| `HVAC_CMD_RESULT` | `cmd_id`, `result` enum (applied, rejected, failed), `reason` enum (range, unsupported, invalid, link, timeout, mismatch) | hvac | api, mqtt |
| `HVAC_PACKET` | `dir` (tx/rx), `len` <= 32, `data[32]`, `t_us`; emitted only while `debug.packets` is on | hvac | mqtt (debug topic), logbus |

## CMD (requests TO components)
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `CMD_HVAC_SET` | `cmd_id`, `origin` (rest, mqtt, ui), partial `SettingsPatch` (optionals) | api, mqtt_bridge | hvac |
| `CMD_REMOTE_TEMP` | `value_c` or clear, `origin` | mqtt_bridge, api | hvac |
| `CMD_OUTDOOR_TEMP` | `source` (mqtt, rest), `value_c` | mqtt_bridge, outdoor | sensors (used only while `source` is the configured `env.out_src`) |

## SENSOR
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `SENSOR_PRESENT` | `present` bool, `kind` enum | sensors | api, mqtt (discovery) |
| `SENSOR_READING` | `EnvReading` (measured + BSEC2 + derived values + demand flags + the fresh outdoor temperature, see `sensors.md`) NaN / -1 = n/a | sensors | mqtt, api, snapshot |

## MQTT
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `MQTT_LINK` | `connected` bool | mqtt glue | led, snapshot, api |

## UI
| Event | Payload | Producer | Consumers |
|---|---|---|---|
| `UI_BTN_SETUP` | - (>= 3 s hold released or reached) | ui_button | net, api (clears lockouts and the setup rate limit) |
| `UI_BTN_RESET` | - (>= 10 s hold) | ui_button | system |

## Rules
- `reason` of `SYS_REBOOT_REQ`/`SYS_REBOOTING`: `user, config, ota, watchdog,
  mqtt, factory_reset`. A factory reset announces itself as `factory_reset`,
  so nobody saves state the erase is about to delete.
- **One-shot events can be lost** (a consumer subscribes later, the queue is
  full). Owners therefore (a) post the critical ones (`BOOT_DONE`,
  `CONFIG_CHANGED`, `SENSOR_PRESENT`, `HVAC_LINK`, `MQTT_LINK`, `SETUP_MODE`,
  `TIME_SYNCED`, `REBOOTING`) with `bus::kCriticalWaitMs` (100 ms) from a
  task, never from the app loop task (the bus forces a wait of 0 there), and
  (b) re-post their current state on `BOOT_DONE`.
- The bus counts drops and never logs on the post path; `main` reports them
  at most once a second and in the health log, together with `queue_peak`,
  `payload_peak_bytes` and `coalesced`. The app event queue holds 16 events
  (sizing rule in `toolchain.md` "Event bus sizing"), the subscriber table 40
  slots (>= 4 stay free, `tools/check.sh`).
- **Latest-value events** (below) are state, not a stream: handlers must not
  count them.
- Commands go through `CMD_*`; **facts** come back as `HVAC_*`. Components
  never mutate another component's state directly.
- `cmd_id` is a monotonically increasing u32 so results can be correlated
  (REST returns it; SSE echoes it).
- Throttling is the consumer's choice (e.g. MQTT status <= 1/30 s unless a
  setting changed), never the producer's.
- Each event has a unit test that its payload is POD and fits the size limit
  (`static_assert`).

## Latest-value events
Four ids only carry "the current value": `HVAC_SETTINGS`, `HVAC_STATUS`,
`SENSOR_READING` and `NET_RSSI` (`components/product/include/e4m/product_latest.hpp`).
The bus keeps one slot per id.
- `bus::post` writes the value into the slot. It queues a notification without
  payload only if none is pending, so the queue holds at most one per id and
  these ids allocate no heap.
- A handler call copies the slot into its stack buffer first: same id, same
  `data` and `size` as before. A value posted while a notification is
  pending replaces the older one; the handler sees the newest value only.
- Consumers treat these events as state: store or forward the newest value,
  never count them or expect one call per post. A handler may run twice for
  the same value (a write between two subscribers queues another
  notification).
- A post still returns false, and counts a drop, when the queue has no room for
  the notification; the value stays in the slot and the next post tries again.
  A payload of the wrong size is dropped and counted.
- Order: a value never arrives later than it would have, and never after an
  event the same producer posted later (`HVAC_SETTINGS` still precedes
  `HVAC_CMD_RESULT`).
- The `BOOT_DONE` re-post of each owner just rewrites the slot.
- `Stats.coalesced` counts the absorbed posts. The list is a table in
  `bus_latest.hpp`; commands, results, packets, link and one-shot events never
  belong in it.

