# Target design: web UI and internationalisation

## UI principles
- **Icon first, words last.** Controls are recognised by symbol and position;
  text is only used where an icon would be ambiguous. Every control still has an
  accessible name (`aria-label`/`title`) from the string table.
- One static single-page app, no framework, no CDN, no web fonts. Vanilla JS
  (ES2020), one CSS file, inline SVG sprite for icons. Target <= 40 KB gzipped
  in total.
- Mobile-first, dark/light via `prefers-color-scheme`, large touch targets.
- Live: the page opens `EventSource('/api/events')` and updates in place;
  controls reflect changes made from MQTT, the remote or other browsers.
- All DOM built with `textContent`/attributes (security.md).
- Works without reload after saving settings; shows a short reconnect state when
  the device reboots.

## Views
| View | Content |
|---|---|
| Login | password field, go |
| Control | big setpoint with +/-, power toggle, mode icon row (auto, dry, cool, fan, heat), fan speed, vane, wide vane, room temperature, env readings (if sensor present), link status dots (HVAC, MQTT, Wi-Fi RSSI), sign out, setup |
| Setup (menu) | Wi-Fi, MQTT, Unit, Device, Maintenance |
| Wi-Fi | scan list, password |
| MQTT | host, port, TLS, CA certificate (only with TLS on), user, password, base topic, name, discovery on/off |
| Unit | C/F display, min/max setpoint, heat supported, LED on/off |
| Device | hostname, time server, time zone, 12h/24h time format, admin password change |
| Maintenance | firmware upload with progress, reboot, factory reset, live log console, debug toggles (MQTT log, MQTT packets) |
The first-boot/portal flow shows only a trimmed Setup view; an unclaimed device
without an open window shows a two line button notice instead.

Setup and every view below it have a back button and, top right, a home button.
Every signed-in view ends with one line: the device's date and time on the
left, its firmware version (`v1.2.3`) on the right.

## Source layout
```
e4x-modules/web/src/        index.html, core.js, core.css, util.js, icons.svg:
                            every page and form that all firmwares have
e4x-modules/web/i18n/       the strings of those, 30 languages
web/src/product.js          control page, unit and sensor forms, setup menu
web/src/helpers.js temp.js  pure functions of this firmware (node tests)
web/src/product.css icons.svg
web/i18n/en.json            strings of this firmware (source of truth)
web/i18n/<lang>.json        optional override, same keys, plus _meta
```
Example `_meta`: `{"name":"Deutsch","dir":"ltr"}`; RTL languages use `"rtl"`.
CSS uses logical properties (`margin-inline-start`, ...) so RTL needs no
second stylesheet.

## String table rules
- Flat keys, dotted groups: `ctl.power`, `set.mqtt.host`, `err.auth`, ...
- Values <= 24 characters by default (a key may declare a larger limit in
  `_limits`). Prefer one word or an abbreviation plus an icon.
- Placeholders `{0}`, `{1}` only. No plural logic; use number-neutral phrasing.
- Numbers, units and dates are formatted in the browser with `Intl` and the
  page `lang`.
- The device never sends human text: API errors are stable codes
  (`err.auth`, `err.range`, ...) that the SPA maps to table strings. Firmware
  logs and HA discovery names are English only.

The build joins both parts into one script, style sheet, icon sprite and table.

## Build (`e4x-modules/tools/build_web.py`, Python 3 stdlib only)
1. Read `platformio.ini` custom option `custom_ui_lang` (default `en`).
2. Merge: start from `en.json`, overlay `<lang>.json` if lang != en. A missing
   key in an override **fails the build** (full coverage required).
3. Emit ONE table (never both languages) as a JSON blob inlined in the page.
   Set `<html lang dir>` from `_meta`.
4. Minify (whitespace/comments only, conservative), gzip -9, emit C++ byte
   arrays (or IDF `EMBED_FILES`) plus ETag = content hash and sizes.
5. Report: gzipped size per asset, and delta versus English.
Unit tests (Python `unittest`, host): merge rules, missing-key failure,
placeholder-count parity, length limits, deterministic output.

## Languages (final step)
Top 30 by total speakers: en, zh (Simplified), hi, es, fr, ar, bn, pt, ru, ur,
id, de, ja, sw, mr, te, tr, ta, vi, ko, it, th, gu, fa, pl, uk, nl, ro, el, he.
(`he`, `ar`, `ur`, `fa` are RTL.) Translations are machine-generated and
unreviewed by native speakers; README says so. `e4x-modules/tools/check_i18n.py` verifies
key coverage, placeholder parity, and length limits for all languages; `check.sh`
also builds the bundle of each language within the size budget.
