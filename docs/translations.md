# Translations

The web UI ships in **English** by default. One other language can replace
English at build time; the image never contains two languages.

**All translations (everything except `en`) are machine-generated and have NOT
been reviewed by native speakers.** Treat wording as a first draft. Corrections
are welcome as edits to `web/i18n/<code>.json`.

## Select a language
Set the option in `platformio.ini` and rebuild:
```
custom_ui_lang = de
```
`tools/pio_web.py` merges `web/i18n/en.json` with `web/i18n/<code>.json` at build
time (a missing key fails the build). Only text strings are language
dependent: firmware logs, API error codes and Home Assistant entity names stay
English. Right-to-left languages set `<html dir="rtl">` and the layout mirrors
through CSS logical properties.

## Status
30 languages by total speakers (English plus 29 translations). All files are
checked by `tools/check_i18n.py` (key coverage, placeholders, 24-character
limit, direction) and every language is bundle-built by `tools/check.sh`.
Size is the gzipped web bundle delta against English (English total
23861 bytes of the 40960 budget); the firmware image grows by the same order
(about 100-200 bytes measured for `ar` and `ja`).

| Code | Language | Dir | Keys | Delta (B) |
|---|---|---|---|---|
| `en` | English | ltr | 205 | +0 |
| `zh` | 简体中文 | ltr | 205 | +502 |
| `hi` | हिन्दी | ltr | 205 | +795 |
| `es` | Español | ltr | 205 | +340 |
| `fr` | Français | ltr | 205 | +327 |
| `ar` | العربية | rtl | 205 | +609 |
| `bn` | বাংলা | ltr | 205 | +729 |
| `pt` | Português | ltr | 205 | +292 |
| `ru` | Русский | ltr | 205 | +823 |
| `ur` | اردو | rtl | 205 | +624 |
| `id` | Bahasa Indonesia | ltr | 205 | +185 |
| `de` | Deutsch | ltr | 205 | +240 |
| `ja` | 日本語 | ltr | 205 | +708 |
| `sw` | Kiswahili | ltr | 205 | +203 |
| `mr` | मराठी | ltr | 205 | +752 |
| `te` | తెలుగు | ltr | 205 | +836 |
| `tr` | Türkçe | ltr | 205 | +299 |
| `ta` | தமிழ் | ltr | 205 | +736 |
| `vi` | Tiếng Việt | ltr | 205 | +487 |
| `ko` | 한국어 | ltr | 205 | +522 |
| `it` | Italiano | ltr | 205 | +219 |
| `th` | ไทย | ltr | 205 | +781 |
| `gu` | ગુજરાતી | ltr | 205 | +731 |
| `fa` | فارسی | rtl | 205 | +700 |
| `pl` | Polski | ltr | 205 | +376 |
| `uk` | Українська | ltr | 205 | +846 |
| `nl` | Nederlands | ltr | 205 | +207 |
| `ro` | Română | ltr | 205 | +341 |
| `el` | Ελληνικά | ltr | 205 | +970 |
| `he` | עברית | rtl | 205 | +384 |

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
