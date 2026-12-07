product: request router, SSE engine, static assets, esp_http_server glue.

## Layout
- Engine (platform): `errors`, `http` (Request/Response), `json_util`,
  `router` (route table + one `auth::authorize()` call), `sse` (SseHub),
  `config_engine` (generic GET/PUT of a settings group).
- Platform: `ports` (setup, wifi scan, log source, debug, system, audit
  log), `platform_routes` (assets, hello, login, logout, password, events,
  net/mqtt config, scan, setup, log, debug, ota, reboot, factory reset),
  `platform_state` (net/sys sections, ota/net/log events), `ota_upload`.
- Product: `product_ports` (IStateSource, ICommandSink), `product_routes`
  (state, hvac, remote_temp, unit/env config), `product_state` (state JSON,
  hvac/env/cmd events), `api.hpp` (assembly of both route groups).
- Glue (not here): `esp_http_server`, sockets, assets, SSE writer.
