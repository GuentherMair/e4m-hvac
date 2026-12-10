"""Static checks on the SPA sources: security rules, string and icon use."""
import json
import re
import unittest

from webtest_common import REPO, build_web, en_table

import mock_server

SRC = REPO / "web/src"
APP = (SRC / "app.js").read_text(encoding="utf-8")
HTML = (SRC / "index.html").read_text(encoding="utf-8")
ICONS = (SRC / "icons.svg").read_text(encoding="utf-8")
EN = {k: v for k, v in en_table().items() if not k.startswith("_")}

# Demand thresholds of the env group: (min, max, default).
DEMAND = {
    "vent_iaq_on": (50, 400, 150), "vent_iaq_off": (25, 350, 100),
    "vent_rh_on": (50, 90, 60), "vent_rh_off": (40, 85, 53),
    "humid_rh_on": (15, 50, 37), "humid_rh_off": (20, 60, 44),
    "demand_dwell_s": (0, 3600, 900),
}

NOT_KEYS = {"e4m.msg"}
DOTTED = re.compile(r"""['"]([a-z][a-z0-9_]*(?:\.[a-z0-9_]+)+)['"]""")
PREFIX = re.compile(r"""['"]([a-z][a-z0-9_]*(?:\.[a-z0-9_]+)*\.)['"]""")


def icon_ids():
    return set(re.findall(r'id="i-([a-z0-9-]+)"', ICONS))


def used_icons():
    pats = [r"\bic\('([a-z0-9-]+)'", r"\bbtn\('([a-z0-9-]+)'", r"\bic: '([a-z0-9-]+)'",
            r"\[\s*'[a-z_]+',\s*'([a-z0-9-]+)',\s*'(?:env|nav)\.",
            r"\bnumDef\('[a-z_]+',\s*'([a-z0-9-]+)'"]
    found = {m for p in pats for m in re.findall(p, APP)}
    for name in ("FAN_IC", "VANE_IC", "WIDE_IC"):
        body = re.search(name + r" = \{(.*?)\};", APP, re.S).group(1)
        found |= set(re.findall(r":\s*'([a-z0-9-]+)'", body))
    found |= set(re.findall(r"'(auto|cool|dry|fan|heat)'", re.search(r"const MODES = \[(.*?)\]", APP).group(1)))
    return found


class Stream(unittest.TestCase):
    def test_handlers_cover_every_event_the_firmware_sends(self):
        # docs/spec/rest-api.md "SSE /api/events"; `reboot` is the last frame
        # before a planned restart and shows the reconnect overlay.
        block = re.search(r"const handlers = \{(.*?)\n\};", APP, re.S).group(1)
        names = set(re.findall(r"^  ([a-z]+):", block, re.M))
        self.assertEqual(names, {"state", "hvac", "env", "net", "cmd", "ota", "log", "ping", "reboot"})
        reboot = re.search(r"^  reboot: \(\) => \{(.*?)^  \},", block, re.S | re.M).group(1)
        self.assertIn("reconnect('mnt.rebooting'", reboot)


class Security(unittest.TestCase):
    def test_no_html_sinks(self):
        bad = re.compile(r"innerHTML|outerHTML|insertAdjacentHTML|document\.write|\beval\s*\(|new Function|javascript:")
        for f in SRC.glob("*.js"):
            self.assertIsNone(bad.search(f.read_text(encoding="utf-8")), f.name)

    def test_no_inline_handlers_or_styles_in_markup(self):
        self.assertIsNone(re.search(r"\son[a-z]+=", HTML))
        self.assertNotIn("style=", HTML)
        self.assertNotIn("<script>", HTML)
        self.assertNotIn("setAttribute('style'", APP)
        self.assertNotIn("cssText", APP)

    def test_no_external_resources(self):
        allowed = {"http://www.w3.org/2000/svg"}
        for name in ("app.js", "app.css", "index.html", "icons.svg", "temp.js", "util.js"):
            text = (SRC / name).read_text(encoding="utf-8")
            for url in re.findall(r"https?://[^\s\"')]+", text):
                self.assertIn(url, allowed, f"{name}: {url}")
        self.assertNotIn("@import", (SRC / "app.css").read_text())
        self.assertNotIn("url(", (SRC / "app.css").read_text())

    def test_every_write_goes_through_the_api_helper(self):
        # fetch only inside api(); XHR only for the OTA upload.
        self.assertEqual(len(re.findall(r"\bfetch\(", APP)), 1)
        self.assertEqual(len(re.findall(r"new XMLHttpRequest", APP)), 1)
        self.assertIn("X-E4M", APP)
        self.assertEqual(APP.count("'X-E4M'"), 1 + 1)  # api() and upload()
        self.assertIn("application/octet-stream", APP)

    def test_password_inputs_are_never_prefilled(self):
        self.assertNotRegex(APP, r"type:\s*'password'[^}]*\bvalue:")
        self.assertIn("autocomplete: d.ty === 'secret' ? 'new-password'", APP)

    def test_logical_css_properties_only(self):
        css = (SRC / "app.css").read_text(encoding="utf-8")
        physical = re.compile(r"(?<![-\w])(margin|padding)-(left|right|top|bottom)\s*:"
                              r"|(?<![-\w])(left|right|top|bottom)\s*:"
                              r"|(?<![-\w])(width|height|min-width|max-width|min-height|max-height)\s*:")
        self.assertEqual([m.group(0) for m in physical.finditer(css)], [])
        self.assertNotIn("text-align: left", css)
        self.assertNotIn("text-align: right", css)

    def test_color_scheme_and_mobile_first(self):
        css = (SRC / "app.css").read_text(encoding="utf-8")
        self.assertIn("prefers-color-scheme: dark", css)
        self.assertIn("prefers-reduced-motion", css)
        self.assertNotIn("max-width", css)
        self.assertIn("viewport", HTML)


class StateDrivenUi(unittest.TestCase):
    """display_f rides in /api/state limits, admin_set in /api/hello."""

    def test_display_unit_comes_from_the_state_limits(self):
        self.assertIn("S.st.limits.display_f", APP)
        self.assertIsNone(re.search(r"\bS\.unit\b", APP))

    def test_unit_config_is_fetched_only_by_its_own_form(self):
        gets = re.findall(r"api\('GET',\s*'/api/config/[a-z]", APP)
        self.assertEqual(len(gets), 0)  # the form builds the path from its group
        self.assertIn("'/api/config/' + group", APP)

    def test_setup_hides_the_admin_password_once_one_exists(self):
        self.assertIn("S.hello.admin_set", APP)

    def test_the_event_stream_follows_tab_visibility_and_uploads(self):
        self.assertEqual(APP.count("new EventSource("), 1)
        self.assertIn("U.liveLink(", APP)
        self.assertIn("awake: () => !D.hidden || S.uploading", APP)
        self.assertIn("D.addEventListener('visibilitychange', () => live.refresh());", APP)
        self.assertRegex(APP, r"S\.uploading = true;(?s:.*?)await upload\((?s:.*?)"
                              r"finally \{\s*S\.uploading = false;\s*live\.refresh\(\);")
        self.assertNotIn("esRetry", APP)

    def test_a_command_result_lost_with_the_stream_is_no_timeout(self):
        self.assertIn("S.drops += 1;", APP)
        self.assertIn("if (S.drops === drops) fail(field, p, 'timeout');", APP)

    def test_scan_polling_ends_with_its_view(self):
        self.assertIn("U.scanPoll(", APP)
        self.assertIsNone(re.search(r"setTimeout\(\(\) => scan\(", APP))
        for view in ("wifi", "setup"):
            body = re.search(r"^VIEWS\.%s = .*?^\};" % view, APP, re.S | re.M).group(0)
            self.assertRegex(body, r"off: (\w+ && )?sb\.stop", view)
        setup = re.search(r"^VIEWS\.setup = .*?^\};", APP, re.S | re.M).group(0)
        self.assertRegex(setup, r"const finish = \(name\) => \{\s*sb\.stop\(\);")

    def test_one_reload_wait_and_safe_hash_lookup(self):
        self.assertIn("const reconnect = U.rebootWait(", APP)
        self.assertIn("U.viewOf(location.hash)", APP)
        self.assertNotIn("PATHS", APP)

    def test_password_inputs_carry_password_manager_hints(self):
        # security.md "Secrets": deliberate, the user name is a hidden field.
        self.assertEqual(set(re.findall(r"autocomplete: '(current-password|new-password)'", APP)),
                         {"current-password", "new-password"})
        self.assertRegex(APP, r"name: 'username', value: 'admin', autocomplete: 'username', readonly: true")

    def test_unclaimed_and_closed_shows_the_hold_notice(self):
        self.assertIn("S.mode = U.entryView(S.hello);", APP)
        view = re.search(r"^VIEWS\.hold = .*?^\};", APP, re.S | re.M).group(0)
        for need in ("t('setup.hold')", "t('setup.then')", "U.watchHold(", "'/api/hello'", "off:"):
            self.assertIn(need, view)
        for banned in ("input", "/api/login", "form"):
            self.assertNotIn(banned, view)
        self.assertLessEqual(max(len(EN["setup.hold"]), len(EN["setup.then"])), 24)


class Strings(unittest.TestCase):
    def test_every_literal_key_exists(self):
        keys = {k for k in DOTTED.findall(APP) if k not in NOT_KEYS}
        self.assertEqual(sorted(k for k in keys if k not in EN), [])

    def test_every_key_is_used(self):
        literals = set(DOTTED.findall(APP)) | set(re.findall(r"\{\{t:([a-z0-9_.]+)\}\}", HTML))
        prefixes = set(PREFIX.findall(APP))
        unused = sorted(k for k in EN if k not in literals and not any(k.startswith(p) for p in prefixes))
        self.assertEqual(unused, [])

    def test_dynamic_prefixes_have_entries(self):
        for p in set(PREFIX.findall(APP)) - {"e4m."}:
            self.assertTrue(any(k.startswith(p) for k in EN), p)

    def test_template_keys_exist(self):
        for k in re.findall(r"\{\{t:([a-z0-9_.]+)\}\}", HTML):
            self.assertIn(k, EN)

    def test_all_rest_and_command_error_codes_have_text(self):
        codes = ["json", "invalid", "range", "length", "format", "cross", "auth", "csrf", "forbidden",
                 "not_found", "method", "busy", "link", "too_large", "locked", "internal", "not_ready",
                 "image", "unsupported", "timeout", "mismatch", "failed", "net", "unknown"]
        for c in codes:
            self.assertIn("err." + c, EN, c)

    def test_every_token_has_text(self):
        tokens = {
            "mode": ["auto", "cool", "dry", "fan", "heat"],
            "fan": ["auto", "quiet", "1", "2", "3", "4"],
            "vane": ["auto", "1", "2", "3", "4", "5", "swing"],
            "wv": ["ll", "l", "c", "r", "rr", "split", "swing"],
            "iaq": ["0", "1", "2", "3", "4", "5", "6"],
            "lvl": ["error", "warn", "info", "debug"],
        }
        for group, toks in tokens.items():
            for t in toks:
                self.assertIn(f"{group}.{t}", EN)
        for f in ("power", "mode", "fan", "vane", "wide_vane"):
            self.assertIn("ctl." + f, EN)

    def test_token_lists_match_the_spec(self):
        for name, toks in {"MODES": "auto cool dry fan heat", "FANS": "auto quiet 1 2 3 4",
                           "VANES": "auto 1 2 3 4 5 swing", "WIDES": "ll l c r rr split swing"}.items():
            body = re.search(r"const " + name + r" = \[(.*?)\];", APP).group(1)
            self.assertEqual(re.findall(r"'([^']+)'", body), toks.split(), name)

    def test_settings_forms_cover_every_field(self):
        fields = {
            "net": ["hostname", "ssid", "psk", "ntp_server"],
            "mqtt": ["host", "port", "user", "password", "base_topic", "discovery",
                     "discovery_prefix", "env_interval_s"],
            "unit": ["display_f", "min_c", "max_c", "step", "heat_supported", "led_enabled",
                     "remote_temp_timeout_s"],
            "env": ["temp_offset_c", "altitude_m", *DEMAND],
        }
        for group, names in fields.items():
            for n in names:
                self.assertRegex(APP, r"\bk: '%s'|numDef\('%s'" % (n, n), f"{group}.{n}")

    def test_limits_match_settings_spec(self):
        self.assertIn("numDef('port', 'plug', 'set.mqtt.port', 1, 65535", APP)
        self.assertIn("'set.mqtt.env_interval_s', 10, 300", APP)
        self.assertIn("'set.unit.min_c', 16, 31", APP)
        self.assertIn("'set.unit.max_c', 16, 31", APP)
        self.assertIn("'set.unit.remote_temp_timeout_s', 30, 3600", APP)
        self.assertIn("'set.env.temp_offset_c', -10, 10", APP)
        self.assertIn("'set.env.altitude_m', -500, 5000", APP)

    def test_demand_limits_match_the_contract(self):
        for key, (lo, hi, _) in DEMAND.items():
            self.assertRegex(
                APP, rf"numDef\('{key}', '[a-z]+', 'set\.env\.{key}', {lo}, {hi}, \{{ whole: true")
        self.assertEqual(mock_server.DEMAND_FIELDS, DEMAND)

    def test_demand_thresholds_sit_in_their_sections(self):
        block = re.search(r"^  env: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        order = re.findall(r"numDef\('([a-z_]+)'|ty: 'head', ic: '([a-z]+)'", block)
        self.assertEqual([a or "#" + b for a, b in order], [
            "temp_offset_c", "altitude_m", "demand_dwell_s",
            "#ventilate", "vent_iaq_on", "vent_iaq_off", "vent_rh_on", "vent_rh_off",
            "#humidify", "humid_rh_on", "humid_rh_off",
            "#outdoor", "out_poll_min", "out_max_age_min", "wall_factor_pct"])
        self.assertIn("U.demandCross(", APP)

    def test_sensor_sections_are_tabs_with_keyboard_and_error_handling(self):
        for part in ("role: 'tablist'", "role: 'tab'", "role: 'tabpanel'", "'aria-controls'",
                     "'aria-labelledby'", "U.tabKey(", "x.button.tabIndex = on ? 0 : -1",
                     "x.panel.hidden = !on", "tabset.pick(x.tab.i)"):
            self.assertIn(part, APP)
        self.assertNotIn("class: 'sec'", APP)
        css = (SRC / "app.css").read_text(encoding="utf-8")
        for sel in (".tabs {", ".tab {", ".tab[aria-selected=true]", ".tab[data-bad]", ".tab:focus-visible"):
            self.assertIn(sel, css)

    def test_device_form_has_the_open_state_switch_and_its_warning(self):
        block = re.search(r"^  device: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        self.assertIn("{ k: 'public_state', ty: 'bool', ic: 'lock', l: 'set.net.public_state' }", block)
        self.assertIn("ty: 'note', ic: 'warning', text: 'set.net.public_state_note', show: (g) => g('public_state')", block)
        self.assertGreater(block.index("public_state_note"), block.index("k: 'public_state'"))
        en = json.loads((SRC.parent / "i18n/en.json").read_text(encoding="utf-8"))
        self.assertIn("set.net.public_state", en)
        self.assertIn("set.net.public_state_note", en)
        self.assertGreaterEqual(en["_limits"]["set.net.public_state_note"], len(en["set.net.public_state_note"]))

    def test_device_form_offers_12_and_24_hour_time(self):
        block = re.search(r"^  device: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        self.assertIn("{ k: 'clock_12h', ty: 'seg', ic: 'clock', l: 'set.net.clock_12h', "
                      "opts: [[true, '12h'], [false, '24h']] }", block)
        self.assertIn("set.net.clock_12h", EN)

    def test_every_page_below_home_has_a_home_button_in_the_corner(self):
        bar = re.search(r"^const setBar = .*?^};", APP, re.S | re.M).group(0)
        self.assertIn("const below = back !== null;", bar)
        last = re.findall(r"^  (.*bar\.append\(.*)$", bar, re.M)[-1]
        self.assertTrue(last.startswith("if (below) bar.append(btn('home', t('nav.home'), () => go('')"), last)
        # setup and its pages pass a way back; only the pages before login pass null
        calls = re.findall(r"^\s*setBar\(([^,]+), ([^)]+)\);", APP, re.M)
        self.assertEqual({k for k, back in calls if back == "null"}, {"'login.title'", "'setup.title'"})
        self.assertEqual({back for _, back in calls} - {"null"}, {"''", "'set'"})

    def test_sign_out_sits_on_the_home_screen_not_in_setup(self):
        control = re.search(r"^VIEWS\.control = .*?^};", APP, re.S | re.M).group(0)
        bar = re.search(r"bar\.append\((.*?)\n  \);", control, re.S).group(1)
        self.assertIn("btn('logout', t('nav.logout'), logout, 'ghost')", bar)
        # settings keeps the corner that holds "home" on the other pages
        self.assertLess(bar.index("btn('logout'"), bar.index("btn('settings'"))
        self.assertNotIn("logout", re.search(r"^VIEWS\.menu = .*?^};", APP, re.S | re.M).group(0))

    def test_text_inputs_and_dropdowns_share_one_height(self):
        css = (SRC / "app.css").read_text(encoding="utf-8")
        rule = re.search(r"^((?:input\[type=\w+\], )+select) \{(.*?)\}", css, re.S | re.M)
        self.assertIsNotNone(rule)
        for kind in ("text", "password", "number"):
            self.assertIn(f"input[type={kind}]", rule.group(1))
        self.assertIn("block-size: var(--tap)", rule.group(2))
        # Safari ignores the height of a native select
        self.assertRegex(css, r"select \{\s*appearance: none;")

    def test_ventilate_tab_explains_why_humidity_is_not_used(self):
        block = re.search(r"^  env: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        self.assertIn("{ k: 'vent_rh_note', ty: 'note', ic: 'warning', of: rhNote }", block)
        self.assertLess(block.index("vent_rh_note"), block.index("'vent_rh_on'"))
        self.assertGreater(block.index("vent_rh_note"), block.index("'vent_iaq_off'"))
        for k in ("vent_rh_on", "vent_rh_off"):
            self.assertRegex(block, rf"numDef\('{k}', 'humidity', 'set\.env\.{k}', \d+, \d+, \{{ whole: true, dim: rhNote \}}")
        for k in ("vent_iaq_on", "vent_iaq_off"):
            self.assertNotIn("dim:", re.search(rf"numDef\('{k}'.*", block).group(0))
        self.assertIn("v !== 'active'", APP)
        # one text per reason the device can name besides "active"
        en = json.loads((SRC.parent / "i18n/en.json").read_text(encoding="utf-8"))
        reasons = {k.split(".")[-1] for k in en if k.startswith("env.gate.")}
        self.assertEqual(reasons, {"no_source", "no_value", "warm", "summer", "no_clock"})
        self.assertIn(".note {", (SRC / "app.css").read_text(encoding="utf-8"))
        self.assertIn(".fld.dim {", (SRC / "app.css").read_text(encoding="utf-8"))

    def test_outdoor_tab_shows_the_last_value_read_only(self):
        block = re.search(r"^  env: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        head, rest = block.split("ty: 'head', ic: 'outdoor'")
        self.assertIn("k: 'out_now', ty: 'live'", rest.split("k: 'out_src'")[0])
        self.assertIn("of: (st) => st.env && st.env.outdoor", rest)
        self.assertIn("fmt: degText", rest)
        self.assertIn("return { upd: form.paint };", APP)
        self.assertIn('"set.env.out_now": "Last value"', (SRC.parent / "i18n/en.json").read_text(encoding="utf-8"))

    def test_outdoor_and_time_zone_fields_match_the_contract(self):
        block = re.search(r"^  env: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        for key, (lo, hi, _) in mock_server.OUTDOOR_FIELDS.items():
            if key.startswith("winter"):
                self.assertRegex(block, rf"k: '{key}', ty: 'select'")
            else:
                self.assertRegex(block, rf"numDef\('{key}', '[a-z]+', 'set\.env\.{key}', {lo}, {hi}, \{{ whole: true")
        for key, src in (("out_src", "seg"), ("out_topic", "text"), ("out_url", "text"),
                         ("out_path", "text"), ("season_on", "bool")):
            self.assertRegex(block, rf"k: '{key}', ty: '{src}'")
        self.assertIn("max: 64, chk: lenCheck(64), show: (g) => g('out_src') === 'mqtt'", block)
        self.assertIn("max: 192, chk: lenCheck(192), show: (g) => g('out_src') === 'rest'", block)
        self.assertIn("max: 32, chk: lenCheck(32)", block)
        self.assertEqual(mock_server.OUT_SOURCES, ("none", "mqtt", "rest"))
        for token in ("'none'", "'mqtt'", "'rest'"):
            self.assertIn(token, block)
        dev = re.search(r"^  device: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        self.assertIn("k: 'tz_offset_min', ty: 'select'", dev)
        self.assertIn("k: 'tz_dst', ty: 'select'", dev)
        self.assertEqual(mock_server.DST_RULES, ("none", "eu", "us", "au", "nz"))
        for token in ("'none'", "'eu'", "'us'", "'au'", "'nz'"):
            self.assertIn(token, dev)

    def test_the_season_rows_show_only_without_an_outdoor_source(self):
        block = re.search(r"^  env: \[(.*?)^  \],", APP, re.S | re.M).group(1)
        self.assertIn("k: 'season_on', ty: 'bool', ic: 'heat', l: 'set.env.season_on', show: (g) => g('out_src') === 'none'", block)
        self.assertEqual(block.count("g('out_src') === 'none' && g('season_on')"), 2)

    def test_the_clock_sits_below_every_page_outside_the_views(self):
        boot = re.search(r"^const boot = .*?^};", APP, re.S | re.M).group(0)
        self.assertLess(boot.index("id: 'main'"), boot.index("id: 'now'"))
        self.assertIn("setInterval(paintClock, 1000)", boot)
        self.assertEqual(APP.count("class: 'now'"), 1)
        # repainted on every view change and state update, only when signed in
        for name in ("upd", "render"):
            self.assertIn("paintClock();", re.search(rf"^const {name} = .*?^}};", APP, re.S | re.M).group(0))
        self.assertIn("S.mode === 'ready'", re.search(r"^const paintClock = .*?^};", APP, re.S | re.M).group(0))

    def test_the_firmware_version_ends_the_clock_line(self):
        boot = re.search(r"^const boot = .*?^};", APP, re.S | re.M).group(0)
        self.assertLess(boot.index("class: 'when'"), boot.index("class: 'ver'"))
        paint = re.search(r"^const paintClock = .*?^};", APP, re.S | re.M).group(0)
        self.assertIn("put(ver, sys.fw ? 'v' + sys.fw : '');", paint)
        # shown before the device has the time: only the left part hides then
        self.assertLess(paint.index("put(ver,"), paint.index("when.hidden = !known;"))
        self.assertIn(".ver { margin-inline-start: auto; }", (SRC / "app.css").read_text(encoding="utf-8"))

    def test_the_clock_and_the_outdoor_tile_use_the_state(self):
        self.assertIn("const tm = sys.time;", APP)
        self.assertIn("U.clockText(s, tm.offset_min, LANG, !!tm.clock_12h)", APP)
        self.assertIn("['outdoor', 'outdoor', 'env.outdoor',", APP)

    def test_demand_chips_need_the_field_and_have_names(self):
        self.assertIn("U.demandState(env && env[x.k])", APP)
        self.assertIn("x.el.hidden = !s;", APP)
        self.assertIn("x.el.setAttribute('aria-label', label)", APP)
        for key in ("env.ventilate", "env.humidify", "env.need", "env.noneed"):
            self.assertIn(key, EN)

    def test_en_values_have_no_trailing_space(self):
        for k, v in EN.items():
            self.assertEqual(v, v.strip(), k)


class Icons(unittest.TestCase):
    def test_every_used_icon_exists(self):
        self.assertEqual(sorted(used_icons() - icon_ids()), [])

    def test_every_icon_is_used(self):
        self.assertEqual(sorted(icon_ids() - used_icons()), [])

    def test_required_icon_set(self):
        need = {"power", "auto", "cool", "dry", "fan", "heat", "quiet", "lvl1", "lvl4", "vane", "v1", "v5",
                "wv-ll", "wv-rr", "temp", "humidity", "pressure", "air", "wifi", "mqtt", "ac", "settings",
                "reboot", "upload", "log", "warning"}
        need -= {"vane"}
        self.assertEqual(sorted(need - icon_ids()), [])

    def test_symbols_are_well_formed(self):
        self.assertEqual(len(re.findall(r'viewBox="0 0 24 24"', ICONS)), len(icon_ids()))
        self.assertEqual(len(re.findall(r"<symbol ", ICONS)), len(re.findall(r"</symbol>", ICONS)))
        self.assertEqual(len(icon_ids()), len(re.findall(r"<symbol ", ICONS)))
        for d in re.findall(r'\bd="([^"]*)"', ICONS):
            self.assertRegex(d, r"^[MmLlHhVvCcSsQqTtAaZz0-9eE.,\s-]+$")


class Bundle(unittest.TestCase):
    def test_build_contains_every_source_file(self):
        res = build_web.build("en")
        js = next(a for a in res.assets if a.path.endswith(".js")).raw.decode()
        for sym in ("E4MTemp", "E4MUtil", "EventSource", "/api/events"):
            self.assertIn(sym, js)
        self.assertNotIn("innerHTML", js)


if __name__ == "__main__":
    unittest.main()
