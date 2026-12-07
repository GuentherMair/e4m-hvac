platform: settings engine: schema, defaults, validation, NVS store.

- Engine (platform): `GroupStore<Codec>`, `SettingsSet<Codec...>`, blob
  framing (version + payload + CRC32), `rules.hpp`, ports in `ports.hpp`.
- Platform groups: `group_net.hpp`, `group_mqtt.hpp`, `group_auth.hpp`.
- PRODUCT groups (HVAC firmware only): `group_unit.hpp`, `group_env.hpp`.
- `settings.hpp` composes this firmware's groups; a new firmware lists its
  own codecs in its own `SettingsSet`.
