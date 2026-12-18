# Target design: settings

NVS only, namespace `e4m`. One **blob per group** (version byte + payload +
CRC32) so a group is written atomically; a corrupt or missing group falls back
to defaults and logs once. Pure `settings/core` owns schema, defaults,
validation and (de)serialisation; the NVS glue only implements `IStore`
(`read(key) -> bytes`, `write(key, bytes)`, `erase_all()`).

## Groups
### `net`
| Key | Type | Rule | Default |
|---|---|---|---|
| `hostname` | string | DNS label `[a-z0-9-]`, 1-32, not leading/trailing `-` | `hvac-<mac6>` |
| `ssid` | string | 1-32 bytes, empty = none | empty |
| `psk` | secret | 8-63 printable ASCII chars, or empty for an open network (no 64 hex raw keys) | empty |
| `tz_offset_min` | i16 | -720..840, multiple of 15 (else `format`) | 0 (UTC) |
| `tz_dst` | enum | `none`, `eu`, `us`, `au`, `nz` (case-insensitive) | `none` |
| `public_state` | bool | `GET /api/state` needs no login on the station side (`rest-api.md`) | `false` |
| `clock_12h` | bool | the web UI shows the time with AM/PM instead of 24-hour | `false` |

Time zone: a standard UTC offset plus a daylight-saving rule, no zone names.
The rules (`units/local_time.hpp`) add 60 min in summer: `eu` last Sunday of
March to last Sunday of October (01:00 UTC); `us` second Sunday of March to
first Sunday of November (02:00 local); `au` first Sunday of October to first
Sunday of April (02:00 / 03:00 local); `nz` last Sunday of September to first
Sunday of April (02:00 / 03:00 local). The clock counts as set from
2024-01-01; before that (no SNTP yet) the device shows no date or time.
Blob version 4; a version 1 blob loads with UTC and no rule, a version 2 blob
with `public_state` off, a version 3 blob with a 24-hour clock.

### `mqtt`
| Key | Type | Rule | Default |
|---|---|---|---|
| `host` | string | <= 64; empty disables MQTT | empty |
| `port` | u16 | 1-65535 | 1883 |
| `user` | string | <= 64 | empty |
| `password` | secret | <= 64 | empty |
| `base_topic` | string | <= 64, no `+ # $`, no leading/trailing `/`, `{host}` expands to the hostname | `e4m/{host}` |
| `discovery` | bool | | true |
| `discovery_prefix` | string | <= 32, topic-safe | `homeassistant` |
| `tls` | bool | encrypted connection, certificate always verified | false |

Blob version 2. A version 1 blob loads with `tls` off; the publish interval at
its end is ignored. The CA certificate is not part of the group: it is a file-like
record of its own (`e4x-modules/docs/mqtt-tls.md`).

### `unit`
| Key | Type | Rule | Default |
|---|---|---|---|
| `display_f` | bool | UI shows Fahrenheit | false |
| `min_c` | u8 | 16-31 | 16 |
| `max_c` | u8 | 16-31, `>= min_c` | 31 |
| `step` | enum | `1` or `0.5` (0.5 only takes effect once the unit reports the extended encoding) | `1` |
| `heat_supported` | bool | false hides/rejects HEAT (cooling-only units) | true |
| `led_enabled` | bool | | true |
| `remote_temp_timeout_s` | u16 | 30-3600 | 300 |

### `env`
| Key | Type | Rule | Default |
|---|---|---|---|
| `temp_offset_c` | f32 | -10..+10, 0.1 steps | 0 |
| `altitude_m` | i16 | -500..5000 | 0 |
| `vent_iaq_on` | u16 | 50-400 | 150 |
| `vent_iaq_off` | u16 | 25-350, `< vent_iaq_on` | 100 |
| `vent_rh_on` | u8 | 50-90 % | 60 |
| `vent_rh_off` | u8 | 40-85 %, `< vent_rh_on` | 53 |
| `humid_rh_on` | u8 | 15-50 % | 37 |
| `humid_rh_off` | u8 | 20-60 %, `> humid_rh_on` | 44 |
| `demand_dwell_s` | u16 | 0-3600 s | 900 |
| `out_src` | enum | `none`, `mqtt`, `rest` (case-insensitive) | `none` |
| `out_topic` | string | <= 64, MQTT filter without `+ # $`, control characters or empty levels, not the base topic nor below it | empty |
| `out_url` | string | <= 192, `http://` or `https://`, printable ASCII | empty |
| `out_path` | string | <= 32, `.key` / `[n]` steps (`json::find_path`); empty = bare number | `.temperature` |
| `out_poll_min` | u16 | 1-1440, REST only | 10 |
| `out_max_age_min` | u16 | 0-1440, 0 = never stale | 120 |
| `wall_factor_pct` | u8 | 50-95 | 70 |
| `season_on` | bool | date-based fallback, used only with `out_src` `none` | false |
| `winter_from` / `winter_to` | u8 | months 1-12, inclusive, `from > to` wraps the year | 11 / 3 |
| `interval_s` | u16 | 10-300, how often the readings are published | 30 |

The demand fields drive the flags (`sensors.md`). A broken order is `cross` on
the `*_off` field if the patch sent it, else on the `*_on` field. `out_src`
`mqtt` without a topic and `rest` without a URL is `required` (the REST layer
reports it as `invalid`). The outdoor value is in Fahrenheit when
`unit.display_f` is set, else in Celsius. The URL may carry an API key, so it
is never logged or published, and GET returns it only to a logged-in session.
Blob version 4; older blobs load with the defaults for the new fields and are
rewritten by the next change. Version 4 added `interval_s`, which was
`mqtt.env_interval_s` before; the old value is not taken over (CHANGELOG.md).

### `auth`
`salt[16]`, `hash[32]`, `iterations u32`. Absent => first boot / setup mode.
Never serialised to REST, logs or MQTT.

### `meta`
`schema u16` (current 1), `bsec_state` blob (<= 200 B, written <= every 4 h).
A newer schema than the firmware knows is left untouched and the group
defaults are used read-only (no downgrade corruption).

## Rules
- Validation is a pure function `validate(group, patch) -> ok | errors[]`
  where each error is `{field, code}` (`range`, `format`, `length`, `required`,
  `cross`). Whole-group atomic: any error rejects the patch, nothing is stored.
- Secrets are write-only: patch semantics are "absent = keep", "present = set",
  a `clear_<name>` flag deletes. Reads expose `<name>_set` booleans.
- Every successful save emits `SYS_CONFIG_CHANGED{group}`; owners apply it
  live (net reconnect, MQTT reconnect, unit limits) - no mandatory reboot
  (legacy rebooted on every save). A reboot is only requested for the hostname
  change if mDNS cannot rename live.
- Runtime-only (never persisted): debug toggles (`log_level`, `debug.mqtt_log`,
  `debug.packets`). They reset on reboot so packet spam cannot persist.
- Factory reset = `IStore::erase_all()` then reboot.
- Tests: defaults, every bound (min-1, min, max, max+1), secret semantics,
  corrupt CRC fallback, unknown schema, round trip, cross-field rules.

## Additions (goal 2)
- `net.ntp_server` string, <= 64, default `pool.ntp.org`, empty disables SNTP.
- `env.interval_s` range is **10-300** (default 30) so controllers can ask for
  faster data; significant changes publish earlier (see `mqtt.md`).
