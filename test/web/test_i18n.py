import json
import unittest

from webtest_common import REPO, build_web, en_table, make_web_copy, override_of, tmp_dir


def table(strings, meta=None, limits=None):
    d = dict(strings)
    d["_meta"] = meta or {"name": "X", "dir": "ltr"}
    if limits is not None:
        d["_limits"] = limits
    return d


class BaseTable(unittest.TestCase):
    def test_real_english_table_is_valid(self):
        en = build_web.parse_table(en_table(), "en")
        self.assertEqual(build_web.check_base(en), [])
        self.assertEqual(en.meta["dir"], "ltr")

    def test_value_limit_default_24(self):
        en = build_web.parse_table(table({"a.b": "x" * 25}), "en")
        self.assertTrue(any("a.b" in e and "length" in e for e in build_web.check_base(en)))
        en = build_web.parse_table(table({"a.b": "x" * 24}), "en")
        self.assertEqual(build_web.check_base(en), [])

    def test_limit_can_be_raised_per_key(self):
        en = build_web.parse_table(table({"a.b": "x" * 30}, limits={"a.b": 32}), "en")
        self.assertEqual(build_web.check_base(en), [])
        en = build_web.parse_table(table({"a.b": "x" * 33}, limits={"a.b": 32}), "en")
        self.assertNotEqual(build_web.check_base(en), [])

    def test_limit_for_unknown_key_is_an_error(self):
        en = build_web.parse_table(table({"a.b": "x"}, limits={"c.d": 40}), "en")
        self.assertNotEqual(build_web.check_base(en), [])

    def test_bad_keys_and_values(self):
        bad = [
            ({"flat": "x"}, "key"),
            ({"A.b": "x"}, "key"),
            ({"a..b": "x"}, "key"),
            ({"a.b": ""}, "empty"),
            ({"a.b": "x\ny"}, "control"),
            ({"a.b": "{x}"}, "placeholder"),
            ({"a.b": "{0"}, "placeholder"),
            ({"a.b": "{0}}"}, "placeholder"),
            ({"a.b": "{-1}"}, "placeholder"),
        ]
        for strings, what in bad:
            with self.subTest(strings=strings):
                en = build_web.parse_table(table(strings), "en")
                self.assertTrue(build_web.check_base(en), what)

    def test_non_string_value_is_rejected(self):
        with self.assertRaises(build_web.BuildError):
            build_web.parse_table({"a.b": 3, "_meta": {"name": "X", "dir": "ltr"}}, "en")

    def test_meta_rules(self):
        for meta in [None, {}, {"name": "X"}, {"name": "X", "dir": "up"},
                     {"name": "", "dir": "ltr"}, {"name": "X", "dir": "ltr", "lang": "no way"}]:
            with self.subTest(meta=meta):
                raw = {"a.b": "x"}
                if meta is not None:
                    raw["_meta"] = meta
                with self.assertRaises(build_web.BuildError):
                    build_web.parse_table(raw, "xx")
        ok = build_web.parse_table({"a.b": "x", "_meta": {"name": "X", "dir": "rtl", "lang": "zh-Hans"}}, "zh")
        self.assertEqual(ok.meta["lang"], "zh-Hans")


class Override(unittest.TestCase):
    def setUp(self):
        self.en = build_web.parse_table(table({"a.b": "Hello {0}", "a.c": "Two", "d.e": "Bye {0} {1}"}), "en")

    def ov(self, strings, **kw):
        return build_web.parse_table(table(strings, **kw), "de")

    def test_full_override_merges(self):
        ov = self.ov({"a.b": "Hallo {0}", "a.c": "Zwei", "d.e": "Tschuess {1} {0}"})
        errors, warnings = build_web.check_override(self.en, ov)
        self.assertEqual((errors, warnings), ([], []))
        merged = build_web.merge(self.en, ov)
        self.assertEqual(merged.strings["a.c"], "Zwei")
        self.assertEqual(merged.meta, ov.meta)

    def test_missing_key_fails(self):
        ov = self.ov({"a.b": "Hallo {0}", "d.e": "x {0} {1}"})
        errors, _ = build_web.check_override(self.en, ov)
        self.assertTrue(any("a.c" in e and "missing" in e for e in errors))

    def test_extra_key_is_only_a_warning_and_is_dropped(self):
        ov = self.ov({"a.b": "H {0}", "a.c": "Z", "d.e": "x {0} {1}", "z.z": "extra"})
        errors, warnings = build_web.check_override(self.en, ov)
        self.assertEqual(errors, [])
        self.assertTrue(any("z.z" in w for w in warnings))
        self.assertNotIn("z.z", build_web.merge(self.en, ov).strings)

    def test_placeholder_parity(self):
        cases = {
            "a.b": ["Hallo", "Hallo {0} {1}", "Hallo {1}"],
            "d.e": ["x {0}", "x {0} {0}", "x {0} {2}"],
        }
        for key, values in cases.items():
            for value in values:
                with self.subTest(key=key, value=value):
                    s = {"a.b": "H {0}", "a.c": "Z", "d.e": "x {0} {1}"}
                    s[key] = value
                    errors, _ = build_web.check_override(self.en, self.ov(s))
                    self.assertTrue(any(key in e and "placeholder" in e for e in errors), errors)

    def test_placeholder_order_may_change(self):
        s = {"a.b": "H {0}", "a.c": "Z", "d.e": "{1} then {0}"}
        self.assertEqual(build_web.check_override(self.en, self.ov(s))[0], [])

    def test_length_limit_uses_english_limit(self):
        s = {"a.b": "H {0}", "a.c": "x" * 25, "d.e": "x {0} {1}"}
        errors, _ = build_web.check_override(self.en, self.ov(s))
        self.assertTrue(any("a.c" in e and "length" in e for e in errors))

    def test_raised_limit_applies_to_override(self):
        en = build_web.parse_table(table({"a.c": "Two"}, limits={"a.c": 40}), "en")
        ok = build_web.parse_table(table({"a.c": "x" * 40}), "de")
        bad = build_web.parse_table(table({"a.c": "x" * 41}), "de")
        self.assertEqual(build_web.check_override(en, ok)[0], [])
        self.assertNotEqual(build_web.check_override(en, bad)[0], [])

    def test_override_limits_are_ignored_with_warning(self):
        ov = self.ov({"a.b": "H {0}", "a.c": "x" * 30, "d.e": "x {0} {1}"}, limits={"a.c": 99})
        errors, warnings = build_web.check_override(self.en, ov)
        self.assertNotEqual(errors, [])
        self.assertTrue(any("_limits" in w for w in warnings))

    def test_length_counts_characters_not_bytes(self):
        en = build_web.parse_table(table({"a.c": "Two"}), "en")
        ov = build_web.parse_table(table({"a.c": "ä" * 24}), "de")
        self.assertEqual(build_web.check_override(en, ov)[0], [])


class Loading(unittest.TestCase):
    def test_load_merged_english_needs_no_override_file(self):
        t, warnings = build_web.load_merged(REPO / "web/i18n", "en")
        self.assertEqual(warnings, [])
        self.assertEqual(t.meta["name"], "English")

    def test_missing_key_fails_the_build_step(self):
        en = en_table()
        ov = override_of(en)
        del ov["ctl.power"]
        web = make_web_copy(self, ("de", ov))
        with self.assertRaises(build_web.BuildError) as cm:
            build_web.load_merged(web / "i18n", "de")
        self.assertIn("ctl.power", str(cm.exception))

    def test_unknown_language_fails(self):
        with self.assertRaises(build_web.BuildError):
            build_web.load_merged(REPO / "web/i18n", "xx")

    def test_language_code_is_not_a_path(self):
        for bad in ["../en", "a/b", "", "EN", "e n"]:
            with self.subTest(code=bad):
                with self.assertRaises(build_web.BuildError):
                    build_web.load_merged(REPO / "web/i18n", bad)

    def test_invalid_json_fails_cleanly(self):
        d = tmp_dir(self)
        (d / "en.json").write_text("{nope", encoding="utf-8")
        with self.assertRaises(build_web.BuildError):
            build_web.load_merged(d, "en")

    def test_duplicate_keys_in_json_fail(self):
        d = tmp_dir(self)
        (d / "en.json").write_text(
            '{"_meta":{"name":"E","dir":"ltr"},"a.b":"x","a.b":"y"}', encoding="utf-8")
        with self.assertRaises(build_web.BuildError):
            build_web.load_merged(d, "en")


class IniLang(unittest.TestCase):
    def read(self, text):
        d = tmp_dir(self)
        p = d / "platformio.ini"
        p.write_text(text, encoding="utf-8")
        return build_web.lang_from_ini(p)

    def test_default_is_en(self):
        self.assertEqual(self.read("[env:a]\nboard = x\n"), "en")
        self.assertEqual(build_web.lang_from_ini(tmp_dir(self) / "missing.ini"), "en")

    def test_reads_option_in_any_section(self):
        self.assertEqual(self.read("[env:a]\ncustom_ui_lang = de\n"), "de")
        self.assertEqual(self.read("[platformio]\ncustom_ui_lang=zh\n"), "zh")
        self.assertEqual(self.read("custom_ui_lang : fr  ; comment\n"), "fr")

    def test_comments_are_ignored(self):
        self.assertEqual(self.read("; custom_ui_lang = de\n# custom_ui_lang = fr\n"), "en")

    def test_empty_value_means_en(self):
        self.assertEqual(self.read("custom_ui_lang =\n"), "en")

    def test_real_platformio_ini_is_readable(self):
        self.assertRegex(build_web.lang_from_ini(REPO / "platformio.ini"), r"^[a-z]{2,3}")


if __name__ == "__main__":
    unittest.main()
