# Target design: testing strategy

Goal: every piece that can be tested without hardware IS tested without
hardware, test-first. Hardware time is for glue only.

## Pyramid
| Level | Where | What |
|---|---|---|
| 1. Unit | `pio test -e native` (Unity), one suite per `components/<n>/core`; the shared modules have their own in `e4x-modules/test` | pure logic: codec, state machines, validators, formatters, schedulers |
| 2. Integration (host) | native, fakes from `test/fakes/` | `hvac` + `cn105` + fake CN105 unit; `api` + `settings` + `auth`; `mqtt_bridge` + fake transport; `net` + fake Wi-Fi |
| 3. Build matrix | `tools/check.sh` | all PlatformIO envs compile; image size, heap budget, warnings-as-errors |
| 4. Device smoke | `tools/device_smoke.py` (agents flash + monitor) | boot log, AP/portal, REST auth, SSE, MQTT with a local broker, button, OTA + rollback |
| 5. Web build | Python `unittest` | `e4x-modules/test/web` on this project, `test/web` for the product part |

## Rules
- TDD: write the failing test first (`/tdd`), then the code. A bug fix starts
  with a test that reproduces it.
- Cores take time and I/O through ports. No `sleep`, no real clocks, no sockets
  in unit tests; fake clock advances explicitly.
- Table-driven tests for value maps, validators, routes x auth, state-machine
  transitions.
- Golden byte vectors for CN105 come from `docs/hvac-protocol.md` (hand-computed
  checksums) plus property tests: encode(decode(x)) round-trips; the decoder
  survives random garbage, truncated frames and byte-at-a-time delivery without
  crashing or mis-framing.
- Fake CN105 unit (`test/fakes/hvac_fake_unit.hpp`): answers connect, info
  requests, set packets; can inject delay, drop, corrupt checksum, garbage, and
  a mid-stream disconnect.
- Each legacy defect in `docs/issues.md` has either a named regression test or
  an "N/A by design" line in a table at the end of this file (filled by the
  review wave).
- No test depends on test order or leaves state behind.
- Coverage target for `core/`: >= 90 % lines (gcov, informational in v1;
  enforced for `cn105`, `auth`, `settings`, `hvac`).

## Layout
```
test/<component>/test_<topic>.cpp     Unity suites
test/fakes/                           uart, heat pump, i2c sensors, mqtt
test/web/                             python unittest and node, product part
e4x-modules/test/                     shared components; their own check.sh
```
`pio test -e native` must run all suites in < 60 s on a laptop.

## `tools/check.sh` (single entry point, exits non-zero on any failure)
It runs `e4x-modules/tools/project_check.sh` for the three environments:
1. layers and event bus subscriber capacity
2. `pio test -e native`
3. the web blob, read back by the shared C++ reader
4. every language: key check and bundle build
5. `e4x-modules/test/web` on this project, then `test/web`
6. `pio run -e atoms3 -e atoms3-nobsec -e atoms3-env4`
7. OTA header check of the built images, image size vs OTA slot

## Device smoke checklist (`tools/device_smoke.py`)
Run: `python3 tools/device_smoke.py --url http://<device> --password <admin> [--broker host[:port]] [--ap-mode]`
(stdlib only; the same script runs against `tools/mock_server.py`, tested in
`test/web/test_device_smoke.py`). `--ap-mode` limits checks to setup-only routes.
Secrets stay off the command line: without the flags the script reads
`E4M_ADMIN_PASSWORD`, `E4M_BROKER_USER` and `E4M_BROKER_PASSWORD` from the environment.

Boot reaches `SYS_BOOT_DONE`; setup AP visible; `GET /api/hello` unauthenticated
works; protected routes return 401 without a session and 403 without `X-E4M`,
both without waiting for the body; a stalled anonymous body is cut after 1 s;
login works; `GET /api/state` shape; SSE delivers a heartbeat; MQTT
availability + discovery + state seen with `mosquitto_sub`; `CMD` via MQTT/REST
reach the (absent) HVAC and report `failed/timeout` cleanly; button holds
(simulated by GPIO if wired, otherwise manual step flagged); good OTA applies;
corrupted/oversize OTA is rejected and the old image keeps running; forced
crash after OTA rolls back.

## Defect regression table (filled during the review wave)
Status: **T** named regression test, **D** fixed by design without a dedicated
test (test gap), **N** not applicable by design, **G** gap. Evidence is
`suite/file::test`, where `S/F` is `test/test_S/test_F.cpp` and `web/F` is
`test/web/F`. All host cases pass; without `E4M_WEB_BLOB` one is skipped.
Suites and files of the shared components are under `e4x-modules/` now.

| ID | Defect (legacy) | St | Evidence |
|---|---|---|---|
| H-01 | `checkLogin()` always true, handler runs after 401 | T | api/matrix::test_legacy_auth_bypass_regression_no_side_effects |
| H-02 | non-string JSON field gives NULL deref and reboot | T | mqtt_bridge/commands::test_wrong_types_reject_the_whole_message; api/hvac::test_whole_body_rejected_on_any_invalid_value |
| H-03 | unknown strings coerced to OFF/HEAT/AUTO | T | mqtt_bridge/commands::test_invalid_tokens_reject_the_whole_message; cn105/encode::test_unencodable_fields_reject_the_whole_patch |
| H-04 | `strcat` onto a literal in the MQTT error path | T | mqtt_bridge/incoming::test_reject_is_logged_to_debug_log_only_when_enabled (fixed text, no echo); mqtt_bridge/fuzz::test_hostile_payloads_never_crash_and_never_reboot_by_accident |
| H-05 | blocking `mqttConnect()` stalls HVAC polling | D | `mqtt_bridge/src/mqtt_glue.cpp` (esp-mqtt task + bridge task), `hvac/src/hvac_task.cpp` (own task) |
| H-06 | blocking `hp.connect()` freezes the main task 2-4 s | T | hvac/link::test_connect_failure_backoff_and_baud_fallback |
| H-07 | `HVAC_BITRATE` 2048 instead of 2400 | T | hvac/link::test_connect_success_timeline (2400 first); hvac/link::test_fallback_unit_at_9600_connects_and_baud_is_remembered |
| H-08 | F to C truncates, six setpoints drift | T | units/units::test_regression_legacy_fahrenheit_setpoints_survive; web/temp.test.js 'legacy drift cases keep their setpoint through F' |
| H-09 | limits converted with the old unit flag | T | api/config::test_unit_and_env_put (display_f plus min/max in one PUT, Celsius only) |
| H-10 | min/max not checked as a pair, nothing on load | T | settings/groups::test_unit_cross_min_max; settings/engine::test_stored_values_are_validated_on_load |
| H-11 | unrounded setpoint, resend loop | T | hvac/command::test_non_integer_setpoint_on_legacy_unit_settles_without_resends |
| H-12 | 30 s grace reverts remote changes, lost command silent | T | hvac/state::test_remote_control_change_appears_and_is_not_reverted; hvac/command::test_unit_that_acks_but_ignores_everything_fails_with_mismatch |
| H-13 | null `strcmp` before the first settings reply | T | hvac/command::test_commands_before_the_first_settings_reply_are_held; hvac/state::test_snapshot_is_empty_until_the_first_reply |
| H-14 | `/cc` bad temperature: no reply, partial apply | T | api/hvac::test_whole_body_rejected_on_any_invalid_value |
| H-15 | MQTT partial apply, silent drop | T | mqtt_bridge/commands::test_one_bad_field_rejects_valid_siblings; mqtt_bridge/incoming::test_invalid_message_is_answered_with_its_id |
| H-16 | any `reboot` key reboots, also when retained | T | mqtt_bridge/incoming::test_sys_set_reboot_only_for_literal_true; mqtt_bridge/incoming::test_retained_reboot_never_reboots_across_reconnects |
| H-17 | stale, unretained `settings`, nothing after reconnect | T | mqtt_bridge/state::test_state_is_published_on_connect_with_known_values; mqtt_bridge/lifecycle::test_qos_and_retain_table |
| H-18 | one 30 s throttle drops updates | T | mqtt_bridge/state::test_operating_and_remote_active_publish_immediately_inside_the_window; mqtt_bridge/state::test_a_failed_publish_does_not_consume_the_throttle |
| H-19 | bogus state published after a failed connect | T | mqtt_bridge/state::test_initial_state_before_any_unit_report_is_just_the_link |
| H-20 | no-heat flag not enforced | T | hvac/command::test_heat_unsupported_is_rejected_and_other_modes_work; api/hvac::test_heat_needs_unit_support |
| H-21 | 32-bit `millis()` wrap in timers | D | 64-bit us `IClock` (`app_events/include/e4m/ports.hpp`); wrap tests exist only for uptime, mqtt, ota, button, reboot; hvac, net, sensors never run near 2^32 ms (`FakeClock` starts at 0) |
| H-22 | CONNACK refusal stops MQTT for good | D | `mqtt_bridge/src/mqtt_glue.cpp` (esp-mqtt auto-reconnect 5 s, refusal logged in `MQTT_EVENT_ERROR`) |
| H-23 | CN105 parser stack overflow for N > 22 | T | cn105/decoder::test_oversize_boundaries; cn105/decoder::test_oversize_then_valid_frame |
| H-24 | secrets logged and echoed, MQTT plain TCP | T | logbus/redact::test_table_redaction; api/config::test_net_put_sets_values_and_hides_the_psk (MQTT TLS is optional, security.md) |
| H-25 | config read without NUL, parse result unchecked | T | json/property::test_reader_never_reads_past_exact_size_input; settings/engine::test_crc_corruption_at_every_byte_falls_back_to_defaults |
| H-26 | `temperature` a truncated string, mixed rounding | T | mqtt_bridge/payloads::test_hvac_state_golden_matches_the_spec_example; mqtt_bridge/payloads::test_hvac_state_omits_nan_and_formats_half_degrees |
| H-27 | `wideVane` published, `widevane` accepted | T | mqtt_bridge/state::test_every_token_goes_out_and_comes_back_in |
| H-28 | unknown wire byte decodes to first map entry | T | cn105/reply::test_settings_unmapped_byte_nulls_only_its_field; hvac/state::test_unmapped_reply_field_keeps_the_previous_value |
| H-29 | setpoint 15.5 reads `TEMP[-1]` | T | cn105/encode::test_setpoint_legacy_rounds_half_up (15.5 gives 16); cn105/maps::test_quantize_result_is_encodable |
| H-30 | packet callback always length 22 (stack bytes) | T | hvac/state::test_debug_packets_only_when_enabled_and_capped_at_32 |
| H-31 | remote room temperature never used | T | hvac/remote::test_remote_temperature_is_quantised_sent_and_reported; hvac/remote::test_remote_temperature_refreshes_every_30_seconds |
| H-32 | poll rotation wastes slots on 04/09 | T | hvac/poll::test_polling_rotation_and_gaps |
| H-33 | topic parts unvalidated, publish results ignored | T | mqtt_bridge/topics::test_hostile_templates_are_rejected; mqtt_bridge/lifecycle::test_failed_online_blocks_the_rest_and_is_retried |
| H-34 | VLA sized by payload length | T | mqtt_bridge/incoming::test_oversize_payload_is_dropped_and_counted; mqtt_bridge/commands::test_parse_is_memory_safe_on_exact_sized_input |
| H-35 | `environment` published without a sensor | T | mqtt_bridge/env::test_readings_are_dropped_while_the_sensor_is_absent; mqtt_bridge/env::test_unavailable_fields_are_omitted_never_null_or_nan |
| H-36 | `debug` returns early, only "ON" counts | T | mqtt_bridge/incoming::test_sys_set_combines_debug_and_reboot; mqtt_bridge/commands::test_sys_set_one_bad_part_rejects_all_including_reboot |
| H-37 | availability hides the heat pump link | T | mqtt_bridge/state::test_link_loss_marks_the_state_stale |
| H-38 | `rxPin > 0 && rxPin > 0` typo | N | HeatPump library not used; pins in `board/include/e4m/board.hpp` |
| H-39 | HeatPump/PubSubClient used from several tasks | D | `hvac/src/hvac_task.cpp` (command queue, single owner), `mqtt_glue.cpp` (bridge task + queue), `api/src/adapters.cpp` (mutexed snapshot); no thread test |
| H-40 | web form re-posts the setpoint on any change | T | web/temp.test.js 'legacy drift cases keep their setpoint through F' (UI sends per-control patches; no DOM test) |
| H-41 | pending-read stall, endless resend | T | hvac/command::test_unit_that_acks_but_ignores_everything_fails_with_mismatch; hvac/poll::test_single_lost_reply_does_not_drop_the_link |
| H-42 | iSee in the wanted/current compare, empty set packet | D | `hvac/core`: no standing wanted state, patches carry flagged fields only (cn105/encode::test_empty_patch_sends_nothing); no test flips `isee` alone |
| H-43 | uint8 wrap bypasses the range check | T | settings/groups::test_unit_numeric_bounds (hi+256, hi+65536); api/hvac::test_whole_body_rejected_on_any_invalid_value (2^32+22) |
| H-44 | early commands lost, retained `set` at boot | T | hvac/command::test_commands_before_the_first_settings_reply_are_held; mqtt_bridge/incoming::test_retained_commands_are_ignored_entirely |
| H-45 | `/cc` compares with reported value, cannot cancel | T | hvac/command::test_commands_queued_behind_a_busy_transaction_merge; hvac/command::test_a_command_equal_to_the_current_state_still_completes |
| W-01 | auth never rejects | T | api/matrix::test_legacy_auth_bypass_regression_no_side_effects |
| W-02 | `/reset` and `/reboot` open, any method | T | api/system::test_legacy_get_reboot_and_reset_do_nothing; api/system::test_reboot_needs_session_and_csrf |
| W-03 | unauthenticated firmware upload | T | api/ota::test_route_authorises_before_the_first_byte (signed images out of scope, security.md) |
| W-04 | open WebSerial console | T | api/system::test_log_needs_a_session (no websocket console exists) |
| W-05 | OTA errors ignored, false success, stuck updater | T | api/ota::test_write_failure_aborts_and_keeps_the_old_image; api/ota::test_peer_abort_frees_the_slot_for_a_retry |
| W-06 | secrets logged in clear text | T | api/login::test_wrong_password_is_401_and_logged_without_the_password (rig scans every audit line); logbus/redact::test_table_redaction |
| W-07 | stored secrets written back into forms | T | api/config::test_net_put_sets_values_and_hides_the_psk; web/test_source.py::Security::test_password_inputs_are_never_prefilled |
| W-08 | no HTML escaping, stored XSS | T | web/test_source.py::Security::test_no_html_sinks; web/syntax.test.js 'sources never use dynamic HTML or code sinks'; api/config::test_control_characters_and_markup_are_escaped_in_output |
| W-09 | replayable Digest, plaintext password at rest | T | auth/password::test_record_never_contains_the_password; auth/session::test_idle_expiry_boundary_and_sliding_window (plain HTTP accepted, decisions.md) |
| W-10 | `/cc` bad temperature: no reply | T | api/hvac::test_whole_body_rejected_on_any_invalid_value |
| W-11 | enum values not whitelisted | T | api/hvac::test_whole_body_rejected_on_any_invalid_value; mqtt_bridge/commands::test_invalid_tokens_reject_the_whole_message |
| W-12 | Fahrenheit page unusable, setpoints drift | T | web/temp.test.js 'in F every press changes the shown value', 'legacy drift cases keep their setpoint through F' |
| W-13 | HEAT option hidden, unit flips from HEAT to AUTO | D | `web/src` / `e4x-modules/web/src` (HEAT button stays visible while active, per-control patch); server rule tested under H-20; no DOM test |
| W-14 | restart inside the web task before the reply leaves | T | api/system::test_reboot_replies_first_then_restarts; system/reboot::test_request_never_acts_synchronously |
| W-15 | double form submit | D | `web/src` / `e4x-modules/web/src` (one `submit` listener, button disabled on submit); no DOM test |
| W-16 | portal page gives no feedback | D | `web/src` / `e4x-modules/web/src` setup view; only the API flow is tested (web/test_mock_server.py::SetupMode::test_first_boot_flow) |
| W-17 | SPIFFS format without remount, unchecked writes | T | api/config::test_store_failure_is_a_500_not_a_lie (`settings/src/settings_idf.cpp` init_nvs erases and re-inits) |
| W-18 | unbounded wait for an IP | T | net/state::test_connect_timeout_after_association_means_no_ip |
| W-19 | setup AP key is the login password | T | net/naming::test_setup_ap_password_is_full_mac_lowercase_hex |
| W-20 | open AP, unauthenticated provisioning | T | net/state::test_first_boot_window_closes_at_exactly_ten_minutes; net/state::test_five_minutes_of_failing_sta_open_the_ap_but_not_setup_mode; auth/authorize::test_setup_routes_only_in_open_setup_window_on_ap; api/setup::test_setup_allows_five_attempts_per_rolling_minute; api/setup::test_setup_attempts_are_logged_with_source_and_outcome (residual risks below) |
| W-21 | AP on 192.168.1.0/24, captive detection unverified | D | `net/src/wifi_driver.cpp` (192.168.4.1/24, DHCP offers DNS, no option 114); logic tested: net/captive::test_probe_path_table |
| W-22 | no validation or length limits | T | api/config::test_validation_errors_carry_code_and_field; settings/groups::test_net_string_bounds |
| W-23 | loader without NUL, errors ignored | T | json/property::test_reader_never_reads_past_exact_size_input; settings/robust::test_every_group_survives_corruption_at_every_byte |
| W-24 | four files, absent field blanks a value | T | api/config::test_psk_absent_keeps_empty_opens_and_clear_flag_deletes; api/config::test_one_bad_field_rejects_the_whole_patch |
| W-25 | limits: wrong unit, reset instead of clamp, min > max | T | settings/groups::test_unit_cross_min_max; settings/groups::test_unit_out_of_range_reports_range_not_cross |
| W-26 | 5 min AP window then reboot loop | T | net/state::test_wifi_down_for_a_day_never_stops_retrying_and_never_gives_up |
| W-27 | 32-bit deadline wrap | D | = H-21 |
| W-28 | uptime format, version, `signature` race | T | system/format::test_uptime_round_trips_every_second_of_two_days_and_at_boundaries (version is the `PROJECT_VER` constant) |
| W-29 | mDNS never started | D | `net/src/net_services.cpp` (`mdns_init`, `_http._tcp`); no test |
| W-30 | no 404/405, junk URLs serve the menu | T | api/router::test_wrong_method_is_405_with_allow; api/router::test_unknown_api_paths_are_404_json |
| W-31 | 0.00 for absent sensors, derived value missing | T | api/state::test_no_sensor; api/state::test_never_prints_nan_inf_or_null |
| W-32 | setpoint label, typed value, half-degree nudge | T | web/temp.test.js 'shown C value returns the same setpoint' (stepper-only UI) |
| W-33 | dead code, ESP8266 branches, unused keys | N | not ported; unused UI keys fail web/test_source.py::Strings::test_every_key_is_used |
| W-34 | shipped UI language German | D | `platformio.ini` `custom_ui_lang = en`; no test pins the shipped value (web/test_i18n.py::IniLang covers the parser default only) |
| W-35 | factory reset leaves Wi-Fi credentials in the driver store | T | settings/facade::test_factory_reset_erases_and_restores_defaults_silently (single store; `wifi_driver.cpp` WIFI_STORAGE_RAM untested) |
| W-36 | HeatPump and globals shared across tasks | D | = H-39 |
| W-37 | `strcat` onto a literal | T | = H-04 |
| W-38 | no CSRF protection | T | api/matrix::test_session_without_csrf_header_changes_nothing; auth/cookie::test_set_cookie_exact_value (SameSite=Strict) |
| W-39 | `/cc` uint8 wrap, NaN from the script | T | api/hvac::test_whole_body_rejected_on_any_invalid_value |
| W-40 | "applied" before the unit confirms, offline unreported | T | hvac/command::test_command_applied_end_to_end; hvac/command::test_link_down_fails_with_link_and_pending_commands_too |
| W-41 | per-chunk auth, leaked 401 responses | T | api/ota::test_route_authorises_before_the_first_byte; api/ota::test_after_a_refusal_more_chunks_get_no_further_work |
| W-42 | no body size cap | T | api/hostile::test_every_json_route_enforces_the_4096_byte_boundary; api/router::test_size_limit_by_declared_length |
| W-43 | empty hostname and SSID leave no AP | T | net/naming::test_effective_hostname_falls_back_when_invalid_or_empty; net/naming::test_setup_ap_ssid_uses_last_three_bytes_uppercase_padded |
| P-01 | `HVAC_BITRATE` 2048 | T | = H-07 |
| P-02 | uptime string fragile, wraps at 49.7 d | T | system/format::test_uptime_table; system/format::test_uptime_past_the_32_bit_millisecond_wrap |
| P-03 | `millis() > deadline` wrap | D | = H-21 |
| P-04 | blocking waits in the single main task | D | tasks and timers: `hvac_task.cpp`, `mqtt_glue.cpp`, `status_led_idf.cpp`; parts tested: hvac/link::test_connect_failure_backoff_and_baud_fallback, sensors/sht40::test_read_waits_for_ready_time_without_bus_traffic |
| P-05 | `DEBUG` default prints secrets, open console | T | logbus/redact::test_table_redaction; api/system::test_log_needs_a_session |
| P-06 | temperature stored in F, 1 F resolution | T | mqtt_bridge/payloads::test_env_state_golden_full_bsec_document (Celsius, 0.1) |
| P-07 | altitude from fixed reference, expected pressure 0 | T | sensors/derived::test_sea_level_pressure; mqtt_bridge/env::test_pressure_sl_only_when_altitude_is_set |
| P-08 | missing sensor published as 0, no chip ID check | T | sensors/scheduler::test_absent_sensor_probes_every_minute_and_emits_nothing; sensors/bmp280::test_begin_accepts_bmp280_chip_ids_only |
| P-09 | BMP280 temperature paired with SHT40 humidity | T | sensors/env4::test_full_unit_first_reading (temperature from the SHT40) |
| P-10 | SCD4X comment beside SHT4X include | N | comment, not carried over |
| P-11 | language chosen by unquoted preprocessor macro | T | web/test_i18n.py::IniLang::test_default_is_en; web/test_i18n.py::Loading::test_language_code_is_not_a_path |
| P-12 | unused declarations | N | not ported (mDNS and remote temperature are real features now: W-29, H-31) |
| P-13 | `PROGMEM` constants defined in headers | N | Arduino idiom; C++17 `constexpr`, pins in `board.hpp` |
| P-14 | malformed `CONFIG_ASYNC_TCP_RUNNING_CORE` | N | AsyncTCP not used; task cores in `board/include/e4m/product_rtos.hpp`, `e4m/rtos.hpp` |
| P-15 | global `String`s shared between tasks | D | = H-39 |
| P-16 | unbounded IP wait | T | = W-18 |
| P-17 | SPIFFS rewritten in place, power cut corrupts | T | settings/engine::test_torn_write_is_detected_on_next_boot_and_memory_stays_valid; settings/blob::test_open_detects_truncation_and_extension |
| P-18 | `TESTING_WITHOUT_HVAC` hack | T | hvac/link::test_connect_failure_backoff_and_baud_fallback (no unit, nothing blocks); api/state::test_hvac_never_connected |
| P-19 | LED at full brightness, ambiguous colours | T | status_led/render::test_brightness_cap_holds_for_all_states_and_times; status_led/render::test_priority_resolution_for_every_subset |
| P-20 | ESP8266 and non-Atom branches | N | single board; pins in `board.hpp` |
| P-21 | setup AP key is the login password | T | = W-19 |
| P-22 | restart right after the reply, no clean MQTT `offline` | G | reply-first restart is tested (api/system::test_reboot_replies_first_then_restarts) but `system_idf.cpp` calls plain `esp_restart()`; retained `availability=online` lingers until the LWT fires |
| P-23 | `getId()` reversed, unpadded MAC bytes | T | net/naming::test_default_hostname_is_lowercase_and_valid; system/format::test_mac_suffix_keeps_network_order_and_padding |
| P-24 | `loop()` never sleeps, mixes duties | D | per-concern tasks and timers; sleep helpers tested: hvac_glue_wait/wait::test_rounds_up_so_the_wake_is_never_early, sensors_glue_helpers/helpers::test_wait_due_overdue_round_up_and_cap |
| P-25 | unused text keys, hard-coded strings | T | web/test_source.py::Strings::test_every_key_is_used; web/test_source.py::Strings::test_every_literal_key_exists |
| P-26 | licence mix of dependencies | D | decisions.md "Licence"; `vendor/` untracked (BSEC fetched by `tools/fetch_bsec2.py`); `dependencies.lock` holds only IDF, led_strip, mdns |
| P-27 | console and HVAC UART assignment | D | `sdkconfig.defaults` (`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`), `hvac/src/uart_port.hpp` (`UART_NUM_1`) |
| P-28 | pressure Pa vs hPa, unit strings hard-coded | T | mqtt_bridge/discovery::test_sensor_device_classes_units_and_state_class; mqtt_bridge/payloads::test_env_state_golden_full_bsec_document |
| P-29 | button never read, no recovery path | T | ui_button/button::test_setup_fires_at_exactly_3_0_s; ui_button/button::test_reset_fires_at_exactly_10_0_s |

### Counts
| Status | H | W | P | Total |
|---|---|---|---|---|
| T regression test | 39 | 34 | 17 | **90** |
| D by design, no dedicated test | 5 | 8 | 6 | **19** |
| N not applicable by design | 1 | 1 | 5 | **7** |
| G gap | 0 | 0 | 1 | **1** |
| Total | 45 | 43 | 29 | **117** |

### Gaps, by legacy severity
**G (fix):**
1. P-22 (medium): `system/src/system_idf.cpp` calls plain `esp_restart()`, so a REST reboot never publishes `offline` or closes MQTT; the retained `availability=online` stays until the LWT fires (about 45 s). Fix: an `esp_register_shutdown_handler` that makes the bridge publish `offline` and disconnect; test: `Bridge` emits one retained `offline` on a shutdown call, plus a smoke check that `mosquitto_sub` sees it within 1 s of `POST /api/reboot`.

**D rows that deserve a test:**
1. H-05 (high): nothing shows HVAC polling continues while the broker is down or blackholed. Device smoke: blackhole the broker, assert the `HVAC_PACKET` cadence is unchanged.
2. H-39, W-36, P-15 (medium): single-owner threading is unverified. Add a `tools/check.sh` rule (only `hvac_task.cpp` touches the `Hvac` object; callers use the bus) and, if feasible, a TSan host run of the api snapshot adapter.
3. H-21, W-27, P-03 (medium): add a start offset to `FakeClock` and run the hvac, net, sensors and mqtt rigs at 2^32 ms minus 5 s; timelines must match the offset-0 run.
4. H-22 (medium): device smoke with a broker that answers CONNACK 5, then recovers; the client must reconnect.
5. P-04 (medium), P-24 (low): no direct test; add a `check.sh` grep that bans `vTaskDelay`/`delay` in `components/*/core` and `main/` loops (today only `dns_server.cpp`, `bus_idf.cpp`, `main.cpp` use it).
6. W-13, W-15, W-16 (medium): UI behaviour has no DOM test. Add a node test with a minimal DOM stub (or a source assertion): HEAT button stays visible while active, Save disables on submit, setup view shows a "saved, connecting" state.
7. W-21, W-29 (low): device smoke: AP DHCP offer carries the DNS option and probes redirect; `<hostname>.local` resolves.
8. H-42 (low): host test: flip `unit.s.isee` mid-run, expect zero set packets.
9. W-34 (low): a test that pins the shipped `custom_ui_lang = en`.
10. P-26, P-27 (low): `check.sh` assertions (console option in `sdkconfig.defaults`, no GPL-only entries in `dependencies.lock`).

### Other findings
- `tools/device_smoke.py` (pyramid level 4, "Device smoke checklist") does not exist; every device-only check above has no automation. Only `main/selftest.cpp` (settings persistence, reset) runs on hardware.
- The firmware serves no `Content-Security-Policy`, `X-Frame-Options` or `Referrer-Policy` (`api/src/http_server.cpp` sets only `Cache-Control` and `nosniff`), while `tools/mock_server.py` serves all three and `web/test_mock_server.py` asserts them: mock and firmware drift. Low (W-08 advice; the XSS class itself is closed by tests). Response headers are asserted only against the mock.
- Accepted residual risks, listed in `security.md` "Accepted residual risks": no TLS for HTTP, optional for MQTT (H-24, W-09), no signed images (W-03), setup AP key derivable from beacons and a power cycle re-opening the 10 min first-boot window (W-20).

## Correction (phase 3 scaffold): suite directory names
PlatformIO 6.1 only treats directories named `test_*` as suites (and falls
back to one merged binary otherwise). The real layout is therefore
`test/test_<component>/test_<topic>.cpp`, each suite its own binary and
`main()`. `test/fakes/` (shared headers) and `test/web/` keep their names.
A test file must `#include` one header of every component it needs (LDF does
not follow includes inside `test/fakes/`). Mechanism: `docs/spec/toolchain.md`.
