"""Static checks on the product part of the web UI; e4x-modules/test/web has
those on the shared part. Run: python3 -m unittest discover -s test/web
"""
import json
import pathlib
import re
import sys
import unittest

sys.path[:0] = [str(pathlib.Path(__file__).resolve().parents[2] / d)
                for d in ("e4x-modules/test/web", "tools")]

from webtest_common import all_strings, build_web, REPO, Sources  # noqa: E402

import mock_server  # noqa: E402

SRC = REPO / "web/src"
SOURCES = Sources()
APP, CSS, ICONS = SOURCES.app, SOURCES.css, SOURCES.icons
EN = all_strings()

# Demand thresholds of the env group: (min, max, default).
DEMAND = {
    "vent_iaq_on": (50, 400, 150), "vent_iaq_off": (25, 350, 100),
    "vent_rh_on": (50, 90, 60), "vent_rh_off": (40, 85, 53),
    "humid_rh_on": (15, 50, 37), "humid_rh_off": (20, 60, 44),
    "demand_dwell_s": (0, 3600, 900),
}


def icon_ids():
    return set(re.findall(r'id="i-([a-z0-9-]+)"', ICONS))


class StateDrivenUi(unittest.TestCase):
    def test_display_unit_comes_from_the_state_limits(self):
        self.assertIn("S.st.limits.display_f", APP)
        self.assertIsNone(re.search(r"\bS\.unit\b", APP))


class Strings(unittest.TestCase):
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
            "unit": ["display_f", "min_c", "max_c", "step", "heat_supported", "led_enabled",
                     "remote_temp_timeout_s"],
            "env": ["temp_offset_c", "altitude_m", "interval_s", *DEMAND],
        }
        for group, names in fields.items():
            for n in names:
                self.assertRegex(APP, r"\bk: '%s'|numDef\('%s'" % (n, n), f"{group}.{n}")

    def test_limits_match_settings_spec(self):
        self.assertIn("'set.env.interval_s', 10, 300", APP)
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
        block = re.search(r"^DEFS\.env = \[(.*?)^\];", APP, re.S | re.M).group(1)
        order = re.findall(r"numDef\('([a-z_]+)'|ty: 'head', ic: '([a-z]+)'", block)
        self.assertEqual([a or "#" + b for a, b in order], [
            "interval_s", "temp_offset_c", "altitude_m", "demand_dwell_s",
            "#ventilate", "vent_iaq_on", "vent_iaq_off", "vent_rh_on", "vent_rh_off",
            "#humidify", "humid_rh_on", "humid_rh_off",
            "#outdoor", "out_poll_min", "out_max_age_min", "wall_factor_pct"])
        self.assertIn("H.demandCross(", APP)

    def test_ventilate_tab_explains_why_humidity_is_not_used(self):
        block = re.search(r"^DEFS\.env = \[(.*?)^\];", APP, re.S | re.M).group(1)
        self.assertIn("{ k: 'vent_rh_note', ty: 'note', ic: 'warning', of: rhNote }", block)
        self.assertLess(block.index("vent_rh_note"), block.index("'vent_rh_on'"))
        self.assertGreater(block.index("vent_rh_note"), block.index("'vent_iaq_off'"))
        for k in ("vent_rh_on", "vent_rh_off"):
            self.assertRegex(block, rf"numDef\('{k}', 'humidity', 'set\.env\.{k}', \d+, \d+, \{{ whole: true, dim: rhNote \}}")
        for k in ("vent_iaq_on", "vent_iaq_off"):
            self.assertNotIn("dim:", re.search(rf"numDef\('{k}'.*", block).group(0))
        self.assertIn("v !== 'active'", APP)
        # one text per reason the device can name besides "active"
        reasons = {k.split(".")[-1] for k in EN if k.startswith("env.gate.")}
        self.assertEqual(reasons, {"no_source", "no_value", "warm", "summer", "no_clock"})
        self.assertIn(".note {", CSS)
        self.assertIn(".fld.dim {", CSS)

    def test_outdoor_tab_shows_the_last_value_read_only(self):
        block = re.search(r"^DEFS\.env = \[(.*?)^\];", APP, re.S | re.M).group(1)
        head, rest = block.split("ty: 'head', ic: 'outdoor'")
        self.assertIn("k: 'out_now', ty: 'live'", rest.split("k: 'out_src'")[0])
        self.assertIn("of: (st) => st.env && st.env.outdoor", rest)
        self.assertIn("fmt: degText", rest)
        self.assertIn("return { upd: form.paint };", APP)
        self.assertIn('"set.env.out_now": "Last value"', (SRC.parent / "i18n/en.json").read_text(encoding="utf-8"))

    def test_outdoor_and_time_zone_fields_match_the_contract(self):
        block = re.search(r"^DEFS\.env = \[(.*?)^\];", APP, re.S | re.M).group(1)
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
        block = re.search(r"^DEFS\.env = \[(.*?)^\];", APP, re.S | re.M).group(1)
        self.assertIn("k: 'season_on', ty: 'bool', ic: 'heat', l: 'set.env.season_on', show: (g) => g('out_src') === 'none'", block)
        self.assertEqual(block.count("g('out_src') === 'none' && g('season_on')"), 2)

    def test_the_clock_and_the_outdoor_tile_use_the_state(self):
        self.assertIn("const tm = sys.time;", APP)
        self.assertIn("U.clockText(s, tm.offset_min, LANG, !!tm.clock_12h)", APP)
        self.assertIn("['outdoor', 'outdoor', 'env.outdoor',", APP)

    def test_demand_chips_need_the_field_and_have_names(self):
        self.assertIn("H.demandState(env && env[x.k])", APP)
        self.assertIn("x.el.hidden = !s;", APP)
        self.assertIn("x.el.setAttribute('aria-label', label)", APP)
        for key in ("env.ventilate", "env.humidify", "env.need", "env.noneed"):
            self.assertIn(key, EN)


class Icons(unittest.TestCase):
    def test_required_icon_set(self):
        need = {"power", "auto", "cool", "dry", "fan", "heat", "quiet", "lvl1", "lvl4", "vane", "v1", "v5",
                "wv-ll", "wv-rr", "temp", "humidity", "pressure", "air", "wifi", "mqtt", "ac", "settings",
                "reboot", "upload", "log", "warning"}
        need -= {"vane"}
        self.assertEqual(sorted(need - icon_ids()), [])


class Bundle(unittest.TestCase):
    def test_build_contains_every_source_file(self):
        res = build_web.build("en")
        js = next(a for a in res.assets if a.path.endswith(".js")).raw.decode()
        for sym in ("E4MTemp", "E4MUtil", "EventSource", "/api/events"):
            self.assertIn(sym, js)
        self.assertNotIn("innerHTML", js)


if __name__ == "__main__":
    unittest.main()
