"""tools/check_i18n.py: every table must declare its language's direction."""
import json
import subprocess
import sys
import unittest

from webtest_common import REPO, TOOLS, en_table, make_web_copy, override_of

import check_i18n

RTL = {"ar", "fa", "he", "ur"}
FLIP = {"ltr": "rtl", "rtl": "ltr"}


def dir_errors(results):
    out = {c: [e for e in errors if "_meta.dir" in e] for c, (errors, _) in results.items()}
    return {c: e for c, e in out.items() if e}


def shipped():
    return sorted(p.stem for p in (REPO / "web/i18n").glob("*.json"))


class Direction(unittest.TestCase):
    def run_check(self, web):
        return subprocess.run(
            [sys.executable, str(TOOLS / "check_i18n.py"), "--i18n-dir", str(web / "i18n")],
            capture_output=True, text=True)

    def one_language(self, code, direction):
        ov = override_of(en_table(), code, direction)
        return make_web_copy(self, (code, ov), translations=False)

    def test_shipped_tables_declare_the_right_direction(self):
        self.assertLessEqual(RTL, set(shipped()))
        self.assertEqual(dir_errors(check_i18n.check_dir(REPO / "web/i18n")), {})

    def test_every_flipped_shipped_table_fails(self):
        web = make_web_copy(self)
        for path in (web / "i18n").glob("*.json"):
            table = json.loads(path.read_text(encoding="utf-8"))
            table["_meta"]["dir"] = FLIP[table["_meta"]["dir"]]
            path.write_text(json.dumps(table, ensure_ascii=False), encoding="utf-8")
        errors = dir_errors(check_i18n.check_dir(web / "i18n"))
        self.assertEqual(sorted(errors), shipped())
        for code, messages in errors.items():
            want = "rtl" if code in RTL else "ltr"
            self.assertIn(f"'{code}' needs '{want}'", messages[0])

    def test_command_fails_on_a_flipped_copy_only(self):
        for code, good in [("ar", "rtl"), ("fa", "rtl"), ("he", "rtl"), ("ur", "rtl"),
                           ("de", "ltr"), ("zh", "ltr")]:
            with self.subTest(code=code):
                ok = self.run_check(self.one_language(code, good))
                self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
                bad = self.run_check(self.one_language(code, FLIP[good]))
                self.assertEqual(bad.returncode, 1, bad.stdout + bad.stderr)
                self.assertIn(f"'{code}' needs '{good}'", bad.stdout)

    def test_region_subtag_follows_its_language(self):
        for code, direction, count in [("ar-eg", "rtl", 0), ("ar-eg", "ltr", 1),
                                       ("pt-br", "ltr", 0), ("pt-br", "rtl", 1)]:
            with self.subTest(code=code, direction=direction):
                web = self.one_language(code, direction)
                errors = dir_errors(check_i18n.check_dir(web / "i18n"))
                self.assertEqual(len(errors.get(code, [])), count)


if __name__ == "__main__":
    unittest.main()
