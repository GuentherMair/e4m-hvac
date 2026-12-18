# Translations

The web UI ships in **English** by default. One other language can replace
English at build time; the image never contains two languages.

**All translations (everything except `en`) are machine-generated and have NOT
been reviewed by native speakers.** Treat wording as a first draft. Corrections
are welcome as edits to `web/i18n/<code>.json` (here or in `e4x-modules`).

## Select a language
Set the option in `platformio.ini` and rebuild:
```
custom_ui_lang = de
```
Each table has two parts: the shared strings in `e4x-modules/web/i18n/` and the
ones of this firmware in `web/i18n/`. `e4x-modules/tools/pio_web.py` merges the
English tables with those of `<code>` at build time (a missing key fails the build). Only text strings are language
dependent: firmware logs, API error codes and Home Assistant entity names stay
English. Right-to-left languages set `<html dir="rtl">` and the layout mirrors
through CSS logical properties.

## Status
30 languages by total speakers (English plus 29 translations). All files are
checked by `e4x-modules/tools/check_i18n.py` (key coverage, placeholders, 24-character
limit, direction) and every language is bundle-built by `tools/check.sh`.
Size is the gzipped web bundle delta against English (English total
25142 bytes of the 40960 budget); the firmware image grows by the same order
(about 100-200 bytes measured for `ar` and `ja`).

| Code | Language | Dir | Keys | Delta (B) |
|---|---|---|---|---|
| `en` | English | ltr | 212 | +0 |
| `zh` | 简体中文 | ltr | 212 | +498 |
| `hi` | हिन्दी | ltr | 212 | +836 |
| `es` | Español | ltr | 212 | +339 |
| `fr` | Français | ltr | 212 | +340 |
| `ar` | العربية | rtl | 212 | +622 |
| `bn` | বাংলা | ltr | 212 | +762 |
| `pt` | Português | ltr | 212 | +304 |
| `ru` | Русский | ltr | 212 | +851 |
| `ur` | اردو | rtl | 212 | +654 |
| `id` | Bahasa Indonesia | ltr | 212 | +188 |
| `de` | Deutsch | ltr | 212 | +258 |
| `ja` | 日本語 | ltr | 212 | +731 |
| `sw` | Kiswahili | ltr | 212 | +206 |
| `mr` | मराठी | ltr | 212 | +780 |
| `te` | తెలుగు | ltr | 212 | +872 |
| `tr` | Türkçe | ltr | 212 | +311 |
| `ta` | தமிழ் | ltr | 212 | +760 |
| `vi` | Tiếng Việt | ltr | 212 | +497 |
| `ko` | 한국어 | ltr | 212 | +534 |
| `it` | Italiano | ltr | 212 | +230 |
| `th` | ไทย | ltr | 212 | +797 |
| `gu` | ગુજરાતી | ltr | 212 | +747 |
| `fa` | فارسی | rtl | 212 | +713 |
| `pl` | Polski | ltr | 212 | +396 |
| `uk` | Українська | ltr | 212 | +859 |
| `nl` | Nederlands | ltr | 212 | +208 |
| `ro` | Română | ltr | 212 | +333 |
| `el` | Ελληνικά | ltr | 212 | +1009 |
| `he` | עברית | rtl | 212 | +393 |

Verified in a browser: Arabic (right-to-left) and Japanese (CJK) against the
mock device (`tools/mock_server.py --lang <code>`). Other languages are
validated structurally only.

## Open terminology questions (for native review)
Raised by the translators; none blocks use.
- **Vertical / horizontal louver** (`ctl.vane`, `ctl.wide_vane`): rendered as
  louver, vane, flap or airflow direction depending on the language. Hindi,
  Bengali, Gujarati and Urdu use transliterations (loan words).
- **Setpoint** (`ctl.sp`): "target/desired/set temperature" or "consigne" (fr).
- **Unit** (`nav.unit`): ambiguous (indoor unit vs measurement unit); the UI
  means the air-conditioner indoor unit. Chosen words differ (e.g. ru
  "Кондиционер", ko 실내기, pl "Jednostka").
- **Remote** (`ctl.remote`, `set.unit.remote_temp_timeout_s`): means the remote
  ROOM TEMPERATURE feed from an external sensor, not the remote control. Some
  timeout labels are clipped to fit 24 characters (te, ta, th, pl, bn).
- **Factory reset typing** (`mnt.typereset`): the UI only accepts the literal
  Latin word `reset`; the translation keeps that word, so "type reset" is
  sometimes shortened.
- **Air-quality bands** (`iaq.2` ... `iaq.6`): graded by wording only; weakest
  in es, ar, hi, bn, fa.
- **Mode names** in hi and bn are transliterated (auto/cool/dry/heat).
- Some key texts were reworded to fit 24 characters (e.g. `ota.same`,
  `ota.done`, `err.locked`, `setup.admset`).
- **Threshold labels** (`set.env.*_on/off`): terse; es, id, sw and ru read
  telegraphic.
- Regional variants: `pt` leans Brazilian (Salvar, Senha, Usuário, Umidade).
