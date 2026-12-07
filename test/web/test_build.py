import gzip
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import unittest

from webtest_common import (REPO, TOOLS, build_web, en_table, make_web_copy, override_of,
                           pending_keys, tmp_dir)

import check_i18n

CXX = shutil.which("c++")
EXPECTED_PATHS = ["/", "/assets/app.css", "/assets/app.js"]


def build_to(testcase, lang="en", **kw):
    out = tmp_dir(testcase) / "out"
    result = build_web.build(lang, **kw)
    return result, out


def snapshot(out):
    return {p.name: p.read_bytes() for p in sorted(out.iterdir())}


class BuildOutputs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.result = build_web.build("en")

    def test_asset_paths(self):
        self.assertEqual([a.path for a in self.result.assets], EXPECTED_PATHS)

    def test_content_types(self):
        types = {a.path: a.content_type for a in self.result.assets}
        self.assertTrue(types["/"].startswith("text/html"))
        self.assertTrue(types["/assets/app.css"].startswith("text/css"))
        self.assertTrue(types["/assets/app.js"].startswith("application/javascript"))

    def test_gzip_is_valid_and_has_zero_mtime(self):
        for a in self.result.assets:
            with self.subTest(a.path):
                self.assertEqual(a.gz[:4], b"\x1f\x8b\x08\x00")
                self.assertEqual(a.gz[4:8], b"\x00\x00\x00\x00")
                self.assertEqual(gzip.decompress(a.gz), a.raw)

    def test_etag_is_quoted_content_hash(self):
        for a in self.result.assets:
            with self.subTest(a.path):
                want = hashlib.sha256(a.gz).hexdigest()[:16]
                self.assertEqual(a.etag, f'"{want}"')

    def test_index_has_one_table_and_lang_dir(self):
        html = self.result.assets[0].raw.decode("utf-8")
        self.assertTrue(html.startswith('<!doctype html><html lang="en" dir="ltr">'))
        self.assertEqual(html.count('id="i18n"'), 1)
        self.assertNotIn("{{", html)
        m = re.search(r'<script type="application/json" id="i18n">(.*?)</script>', html, re.S)
        table = json.loads(m.group(1))
        self.assertEqual(table["login.pw"], "Password")
        self.assertNotIn("_meta", table)
        self.assertEqual(set(table), {k for k in en_table() if not k.startswith("_")})

    def test_index_title_comes_from_table(self):
        html = self.result.assets[0].raw.decode("utf-8")
        self.assertIn("<title>HVAC</title>", html)

    def test_sprite_is_inline_and_symbols_survive(self):
        html = self.result.assets[0].raw.decode("utf-8")
        self.assertIn('<symbol id="i-power"', html)
        self.assertNotIn("<!--", html)

    def test_js_bundle_has_no_node_export_and_is_strict(self):
        js = next(a for a in self.result.assets if a.path == "/assets/app.js").raw.decode("utf-8")
        self.assertNotIn("module.exports", js)
        self.assertTrue(js.startswith("(()=>{'use strict';"))
        self.assertIn("E4MTemp", js)

    def test_sizes_within_default_budget(self):
        self.assertLessEqual(self.result.total_gz, build_web.DEFAULT_BUDGET)


class Determinism(unittest.TestCase):
    def test_repeated_builds_are_byte_identical(self):
        a, b = tmp_dir(self) / "a", tmp_dir(self) / "b"
        build_web.write_outputs(build_web.build("en"), a)
        build_web.write_outputs(build_web.build("en"), b)
        sa, sb = snapshot(a), snapshot(b)
        self.assertEqual(sa.keys(), sb.keys())
        for name in sa:
            self.assertEqual(sa[name], sb[name], name)

    def test_gzip_helper_is_deterministic_and_roundtrips(self):
        data = b"hello hello hello " * 50
        g1, g2 = build_web.gzip_det(data), build_web.gzip_det(data)
        self.assertEqual(g1, g2)
        self.assertEqual(gzip.decompress(g1), data)
        self.assertEqual(g1[:10], b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\x03")

    def test_rewrite_does_not_touch_unchanged_files(self):
        out = tmp_dir(self) / "o"
        build_web.write_outputs(build_web.build("en"), out)
        p = out / "index.html.gz"
        before = p.stat().st_mtime_ns
        build_web.write_outputs(build_web.build("en"), out)
        self.assertEqual(p.stat().st_mtime_ns, before)


class OutputFiles(unittest.TestCase):
    def setUp(self):
        self.out = tmp_dir(self) / "o"
        self.res = build_web.build("en")
        build_web.write_outputs(self.res, self.out)

    def test_files_written(self):
        names = sorted(p.name for p in self.out.iterdir())
        self.assertEqual(names, ["app.css.gz", "app.js.gz", "index.html.gz",
                                 "manifest.json", "web_assets.cpp", "web_assets.hpp"])

    def test_gz_files_match_assets(self):
        for a in self.res.assets:
            self.assertEqual((self.out / (a.name + ".gz")).read_bytes(), a.gz)

    def test_manifest(self):
        m = json.loads((self.out / "manifest.json").read_text())
        self.assertEqual(m["lang"], "en")
        self.assertEqual([x["path"] for x in m["assets"]], EXPECTED_PATHS)
        for x in m["assets"]:
            self.assertEqual(x["size"], len((self.out / x["file"]).read_bytes()))
        self.assertEqual(m["total_gz"], sum(x["size"] for x in m["assets"]))

    def test_header_declares_contract(self):
        hpp = (self.out / "web_assets.hpp").read_text()
        for needle in ["namespace e4m::web", "struct WebAsset", "const char* path;",
                       "const char* content_type;", "const uint8_t* data;", "size_t size;",
                       "const char* etag;", "extern const WebAsset kWebAssets[];",
                       "extern const size_t kWebAssetCount;", "#pragma once"]:
            self.assertIn(needle, hpp)

    def test_cpp_embeds_exact_bytes(self):
        cpp = (self.out / "web_assets.cpp").read_text()
        for a in self.res.assets:
            self.assertIn(f'"{a.path}"', cpp)
            self.assertIn(a.etag.replace('"', '\\"'), cpp)
            self.assertIn(f", {len(a.gz)}, ", cpp)
        first = self.res.assets[0].gz
        self.assertIn(", ".join(f"0x{b:02x}" for b in first[:8]), cpp)
        self.assertIn("kWebAssetCount", cpp)

    @unittest.skipUnless(CXX, "no C++ compiler")
    def test_generated_cpp_compiles(self):
        r = subprocess.run([CXX, "-std=c++17", "-fsyntax-only", "-Wall", "-Wextra", "-Werror",
                            "-I", str(self.out), str(self.out / "web_assets.cpp")],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    @unittest.skipUnless(CXX, "no C++ compiler")
    def test_generated_cpp_links_and_data_matches(self):
        main = self.out / "main.cpp"
        main.write_text(
            '#include "web_assets.hpp"\n#include <cstdio>\n'
            "int main() {\n"
            "  for (size_t i = 0; i < e4m::web::kWebAssetCount; ++i) {\n"
            "    const auto& a = e4m::web::kWebAssets[i];\n"
            '    std::printf("%s %zu %s %02x%02x\\n", a.path, a.size, a.etag, a.data[0], a.data[1]);\n'
            "  }\n}\n")
        exe = self.out / "t"
        r = subprocess.run([CXX, "-std=c++17", "-I", str(self.out), str(main),
                            str(self.out / "web_assets.cpp"), "-o", str(exe)],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        lines = run.stdout.strip().splitlines()
        self.assertEqual(len(lines), len(self.res.assets))
        for line, a in zip(lines, self.res.assets):
            self.assertEqual(line, f"{a.path} {len(a.gz)} {a.etag} 1f8b")


class Languages(unittest.TestCase):
    def web_with(self, **kw):
        en = en_table()
        de = override_of(en, "Deutsch", **kw)
        return make_web_copy(self, ("de", de))

    def test_override_language_changes_table_and_attrs(self):
        web = self.web_with(login__pw="Passwort")
        res = build_web.build("de", web_dir=web)
        html = res.assets[0].raw.decode("utf-8")
        self.assertIn('lang="de" dir="ltr"', html)
        self.assertIn('"login.pw":"Passwort"', html)
        self.assertNotIn('"login.pw":"Password"', html)
        self.assertEqual(html.count('id="i18n"'), 1)

    def test_rtl_and_explicit_lang_tag(self):
        en = en_table()
        ar = override_of(en, "Arabic", "rtl")
        ar["_meta"]["lang"] = "ar-EG"
        web = make_web_copy(self, ("ar", ar))
        res = build_web.build("ar", web_dir=web)
        self.assertIn('lang="ar-EG" dir="rtl"', res.assets[0].raw.decode("utf-8"))

    def test_missing_key_fails_the_build(self):
        en = en_table()
        de = override_of(en)
        del de["mode.cool"]
        web = make_web_copy(self, ("de", de))
        with self.assertRaises(build_web.BuildError) as cm:
            build_web.build("de", web_dir=web)
        self.assertIn("mode.cool", str(cm.exception))

    def test_extra_key_warns(self):
        en = en_table()
        de = override_of(en)
        de["zz.extra"] = "x"
        web = make_web_copy(self, ("de", de))
        res = build_web.build("de", web_dir=web)
        self.assertTrue(any("zz.extra" in w for w in res.warnings))
        self.assertNotIn("zz.extra", res.assets[0].raw.decode("utf-8"))

    def test_report_has_delta_vs_english_only_for_other_languages(self):
        web = self.web_with(login__pw="Passwort")
        en_res = build_web.build("en", web_dir=web)
        de_res = build_web.build("de", web_dir=web)
        self.assertNotIn("delta", build_web.report(en_res, None).lower())
        text = build_web.report(de_res, en_res)
        self.assertIn("delta", text.lower())
        self.assertRegex(text, r"[+-]\d+")

    def test_html_special_characters_in_title_are_escaped(self):
        en = en_table()
        de = override_of(en, "X", **{"app__title": "<b>&\"'"})
        web = make_web_copy(self, ("de", de))
        html = build_web.build("de", web_dir=web).assets[0].raw.decode()
        self.assertIn("<title>&lt;b&gt;&amp;&quot;&#x27;</title>", html)
        m = re.search(r'id="i18n">(.*?)</script>', html, re.S)
        self.assertNotIn("<", m.group(1))
        self.assertEqual(json.loads(m.group(1))["app.title"], "<b>&\"'")


class Budget(unittest.TestCase):
    def test_over_budget_fails(self):
        with self.assertRaises(build_web.BudgetError):
            build_web.build("en", budget=1000)

    def test_budget_exactly_total_passes(self):
        total = build_web.build("en").total_gz
        build_web.build("en", budget=total)
        with self.assertRaises(build_web.BudgetError):
            build_web.build("en", budget=total - 1)


class Cli(unittest.TestCase):
    def run_cli(self, *args, cwd=None):
        return subprocess.run([sys.executable, str(TOOLS / "build_web.py"), *args],
                              capture_output=True, text=True, cwd=cwd)

    def test_english_build_and_report(self):
        out = tmp_dir(self) / "o"
        r = self.run_cli("--lang", "en", "--out", str(out))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("total", r.stdout.lower())
        self.assertIn("index.html", r.stdout)
        self.assertTrue((out / "web_assets.cpp").exists())

    def test_lang_from_ini_when_flag_absent(self):
        root = tmp_dir(self)
        web = make_web_copy(self, ("de", override_of(en_table(), login__pw="Passwort")))
        ini = root / "p.ini"
        ini.write_text("[env:x]\ncustom_ui_lang = de\n")
        out = root / "o"
        r = self.run_cli("--out", str(out), "--ini", str(ini), "--web-dir", str(web))
        self.assertEqual(r.returncode, 0, r.stderr)
        html = gzip.decompress((out / "index.html.gz").read_bytes()).decode()
        self.assertIn('lang="de"', html)

    def test_missing_key_exits_nonzero_with_message(self):
        de = override_of(en_table())
        del de["ctl.mode"]
        web = make_web_copy(self, ("de", de))
        r = self.run_cli("--lang", "de", "--out", str(tmp_dir(self) / "o"), "--web-dir", str(web))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("ctl.mode", r.stderr)

    def test_budget_flag(self):
        r = self.run_cli("--lang", "en", "--out", str(tmp_dir(self) / "o"), "--budget", "500")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("budget", r.stderr.lower())

    def test_runs_from_any_directory(self):
        out = tmp_dir(self) / "o"
        r = self.run_cli("--lang", "en", "--out", str(out), cwd="/")
        self.assertEqual(r.returncode, 0, r.stderr)


class CheckI18n(unittest.TestCase):
    def run_check(self, web):
        return subprocess.run([sys.executable, str(TOOLS / "check_i18n.py"), "--i18n-dir", str(web / "i18n")],
                              capture_output=True, text=True)

    def test_repository_tables_pass(self):
        results = check_i18n.check_dir(REPO / "web/i18n")
        allowed = {f"missing key '{k}'" for k in pending_keys()}
        self.assertEqual(results["en"], ([], []))
        left = {c: [e for e in errors if e not in allowed] for c, (errors, _) in results.items()}
        self.assertEqual({c: e for c, e in left.items() if e}, {})

    def test_pending_list_holds_only_keys_still_missing(self):
        results = check_i18n.check_dir(REPO / "web/i18n")
        missing = {e for errors, _ in results.values() for e in errors}
        stale = sorted(k for k in pending_keys() if f"missing key '{k}'" not in missing)
        self.assertEqual(stale, [], "remove these from test/web/i18n_pending_keys.txt")

    def test_valid_override_passes(self):
        web = make_web_copy(self, ("de", override_of(en_table())), translations=False)
        r = self.run_check(web)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_reports_every_problem_in_every_language(self):
        en = en_table()
        de = override_of(en)
        del de["ctl.mode"]
        de["login.pw"] = "x" * 30
        de["env.acc"] = "no placeholder"
        fr = override_of(en, "Francais", "up")
        web = make_web_copy(self, ("de", de))
        (web / "i18n/fr.json").write_text(json.dumps(fr))
        r = self.run_check(web)
        self.assertNotEqual(r.returncode, 0)
        out = r.stdout + r.stderr
        for needle in ["ctl.mode", "login.pw", "env.acc", "fr", "dir"]:
            self.assertIn(needle, out)

    def test_extra_keys_do_not_fail(self):
        de = override_of(en_table())
        de["zz.extra"] = "x"
        web = make_web_copy(self, ("de", de), translations=False)
        r = self.run_check(web)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("zz.extra", r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
