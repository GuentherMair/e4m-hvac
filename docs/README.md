# e4m-hvac documentation

Heat pump (Mitsubishi CN105) to MQTT + web UI on an M5Stack Atom S3 Lite
(ESP32-S3), plus a BME688 humidity/air-quality sensor whose data later drives
fresh-air exchangers, purifiers and humidifiers over MQTT (separate firmwares).
English only. Called esp4mitsubishi up to 1.0.1; not affiliated with or
endorsed by Mitsubishi Electric.

Two sets of documents:

| Set | Purpose | Status |
|---|---|---|
| **Legacy** (this folder) | What the old Arduino firmware did, and what was wrong with it | reference, read-only |
| **Spec** (`spec/`) | What the rewrite must do (binding) | the contract for implementers |

Implementers work from `docs/` only.

## Read in this order
1. `spec/decisions.md` - the binding decisions
2. `spec/architecture.md` - components, layers, tasks, budgets
3. `spec/events.md` - the event catalogue
4. `hvac-protocol.md` + `spec/hvac-driver.md` - CN105 wire format and driver behaviour
5. Component specs: `spec/settings.md`, `spec/security.md`,
   `spec/provisioning-net.md`, `spec/sensors.md`, `spec/mqtt.md`,
   `spec/rest-api.md`, `spec/i18n-ui.md`
6. `spec/testing.md` + `spec/toolchain.md` + `flash-layout.md` - how everything is tested, built and laid out in flash
7. `spec/agent-rules.md` - working rules for implementation agents
8. `issues.md` - every legacy defect; none may be re-introduced

## Legacy documents
| File | Content |
|---|---|
| `overview.md` | product, hardware, pins, boot, LED, language mechanism |
| `hvac-protocol.md` | CN105 byte-level protocol, golden vectors |
| `hvac-control-model.md` | settings model, ranges, F/C rules |
| `mqtt-legacy.md` | old MQTT behaviour (not preserved) |
| `web-interface-legacy.md` | old routes, pages, forms, JS |
| `settings-storage.md` | old JSON settings files |
| `networking.md` | Wi-Fi, AP, captive portal, OTA, auth, boot order |
| `environment-sensors.md` | ENV unit behaviour; ENV Pro (BME688) reference |
| `build-and-config.md` | macros, constants, libraries |
| `translations.md` | UI languages, how to select one, review status |
| `issues.md` | consolidated defects (H-, W-, P- IDs) |

## Rules for everyone writing code
- Do not look for, open, or reconstruct the legacy sources or git history.
  Behaviour is defined by these documents; where they are silent, decide
  sensibly and note it in your report.
- Test first. Cores are pure and host-tested (`spec/testing.md`).
- Comments: at most 3 lines per block, at most 80 columns, only where the
  relation is non-obvious.
