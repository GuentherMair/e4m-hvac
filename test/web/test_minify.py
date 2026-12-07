import pathlib
import shutil
import subprocess
import tempfile
import unittest

from webtest_common import REPO, build_web

NODE = shutil.which("node")


def node_check(testcase, source):
    if not NODE:
        testcase.skipTest("node not available")
    with tempfile.TemporaryDirectory() as d:
        p = pathlib.Path(d) / "x.js"
        p.write_text(source, encoding="utf-8")
        r = subprocess.run([NODE, "--check", str(p)], capture_output=True, text=True)
        testcase.assertEqual(r.returncode, 0, r.stderr)


def node_eval(testcase, source):
    if not NODE:
        testcase.skipTest("node not available")
    r = subprocess.run([NODE, "-e", source], capture_output=True, text=True)
    testcase.assertEqual(r.returncode, 0, r.stderr)
    return r.stdout


JS_CASES = {
    "plain": "const a = 1;\nlet b = a + 2; // trailing\n/* block */ console.log(a, b);\n",
    "strings": "const s = 'a  //  b' + \"c /* d */ e\" + 'it\\'s';\nconsole.log(s);\n",
    "template": "const n = 3;\nconsole.log(`x  ${n + 1}  ${`in ${n}`} y // z`);\n",
    "template_braces": "const o = {a: 1};\nconsole.log(`v ${ (() => { return {b: o.a}.b; })() } end`);\n",
    "regex": "const r = /a\\/b[/]c  +/gi;\nconsole.log(r.test('a/b/c'), 'x'.replace(/ +/g, '_'));\n",
    "division": "const a = 8, b = 2, g = 1;\nconsole.log(a / b / g, (a) / 2, [a][0] / 4);\n",
    "plus_minus": "let a = 1, b = 2;\nconsole.log(a + +b, a - -b, a + ++b, a - --b, a++ + b, a-- - b);\n",
    "asi_return": "function f(x) {\n  return\n  x;\n}\nconsole.log(f(1));\n",
    "asi_lines": "const a = 1\nconst b = 2\nconsole.log(a + b)\n",
    "asi_postfix": "let i = 0\ni++\nconsole.log(i)\n",
    "keywords": "const o = {a: 1};\nconsole.log('a' in o, typeof o, o instanceof Object, [1].includes(1));\n",
    "arrow_ternary": "const f = (x) => x ? .5 : 1;\nconsole.log(f(1), f(0));\n",
    "optional_chain": "const o = null;\nconsole.log(o?.a, o?.[0], o ?? 'd');\n",
    "number_dot": "console.log(1 .toString(), 1.5.toFixed(0), 0x10 + 1e3);\n",
    "comment_slash_slash": "const a = 4, b = 2;\nconsole.log(a / /b/.source.length);\n",
    "class": "class A extends Error {\n  constructor(m) {\n    super(m);\n    this.m = m;\n  }\n}\nconsole.log(new A('x').m);\n",
    "for_of": "for (const x of [1, 2]) {\n  console.log(x);\n}\n",
    "label_else": "if (1) {\n  console.log(1);\n} else {\n  console.log(2);\n}\n",
}


class JsTokens(unittest.TestCase):
    def test_tokens_kinds(self):
        toks = [t for t in build_web.js_tokens("a = /x/g; // c\n'q' /* d */")
                if t[0] not in ("ws",)]
        kinds = [k for k, _ in toks]
        self.assertEqual(kinds, ["id", "p", "re", "p", "lc", "nl", "str", "bc"])

    def test_unterminated_constructs_raise(self):
        for src in ["'abc", "`abc", "/* x", "const a = /abc\n/;"]:
            with self.subTest(src=src):
                with self.assertRaises(build_web.BuildError):
                    list(build_web.js_tokens(src))

    def test_optional_chain_before_digit_is_a_ternary(self):
        texts = [t for k, t in build_web.js_tokens("a?.5:1") if k == "p"]
        self.assertEqual(texts[0], "?")


class JsMinify(unittest.TestCase):
    def test_tokens_are_preserved_for_every_case(self):
        for name, src in JS_CASES.items():
            with self.subTest(name):
                out = build_web.minify_js(src)
                self.assertEqual(build_web.significant_tokens(out), build_web.significant_tokens(src))
                node_check(self, out)

    def test_behaviour_is_preserved_for_every_case(self):
        if not NODE:
            self.skipTest("node not available")
        for name, src in JS_CASES.items():
            with self.subTest(name):
                self.assertEqual(node_eval(self, build_web.minify_js(src)), node_eval(self, src))

    def test_comments_and_blank_lines_go(self):
        out = build_web.minify_js("// a\n\n/* b */\n  const x = 1;   \n\n\n")
        self.assertNotIn("//", out)
        self.assertNotIn("/*", out)
        self.assertNotIn("\n\n", out)
        self.assertLess(len(out), 15)

    def test_strings_are_untouched(self):
        out = build_web.minify_js("const s = '  keep  //  this  ';")
        self.assertIn("'  keep  //  this  '", out)

    def test_newline_kept_where_asi_matters(self):
        out = build_web.minify_js("function f(){\n  return\n  1;\n}")
        node_check(self, out)
        self.assertIn("return\n", out)

    def test_real_sources_minify_and_check(self):
        for name in ("temp.js", "util.js", "app.js"):
            with self.subTest(name):
                src = (REPO / "web/src" / name).read_text(encoding="utf-8")
                src = build_web.strip_node_only(src)
                out = build_web.minify_js(src)
                self.assertLess(len(out), len(src))
                self.assertEqual(build_web.significant_tokens(out), build_web.significant_tokens(src))
                node_check(self, "(()=>{'use strict';" + out + "\n})();")

    def test_strip_node_only_removes_marker_and_next_line(self):
        src = "const a = 1;\n//#node-only\nif (typeof module !== 'undefined') module.exports = a;\nconst b = 2;\n"
        out = build_web.strip_node_only(src)
        self.assertNotIn("module", out)
        self.assertIn("const b = 2;", out)


class CssMinify(unittest.TestCase):
    def test_basic(self):
        css = "/* c */\n:root {\n  --a: #fff;\n}\n.a, .b > .c {\n  margin: 0 auto;\n  color: red;\n}\n"
        out = build_web.minify_css(css)
        self.assertEqual(out, ":root{--a:#fff}.a,.b > .c{margin:0 auto;color:red}")

    def test_strings_and_functions_survive(self):
        css = '.a::after { content: "a  ;  b"; width: calc(1px + 2px); font: 1rem/1.4 "A B", serif; }'
        out = build_web.minify_css(css)
        self.assertIn('content:"a  ;  b"', out)
        self.assertIn("calc(1px + 2px)", out)
        self.assertIn('"A B",serif', out)

    def test_descendant_pseudo_space_survives(self):
        out = build_web.minify_css("a :hover { x: y }  a:hover { x: y }")
        self.assertIn("a :hover{", out)
        self.assertIn("a:hover{", out)

    def test_media_query(self):
        out = build_web.minify_css("@media (prefers-color-scheme: dark) { :root { --a: 1; } }")
        self.assertEqual(out, "@media (prefers-color-scheme:dark){:root{--a:1}}")

    def test_unterminated_comment_raises(self):
        with self.assertRaises(build_web.BuildError):
            build_web.minify_css("a { } /* nope")

    def test_real_stylesheet(self):
        src = (REPO / "web/src/app.css").read_text(encoding="utf-8")
        out = build_web.minify_css(src)
        self.assertLess(len(out), len(src) * 0.9)
        self.assertEqual(out.count("{"), out.count("}"))
        self.assertNotIn("/*", out)


class HtmlSvg(unittest.TestCase):
    def test_html_comments_and_indent(self):
        out = build_web.minify_html("<!-- x -->\n<div>\n  <p>a</p>\n</div>\n")
        self.assertEqual(out, "<div><p>a</p></div>")

    def test_sprite_inner(self):
        svg = '<?xml version="1.0"?>\n<svg xmlns="x">\n<!-- c -->\n<symbol id="a"><path d="M0 0"/></symbol>\n</svg>\n'
        self.assertEqual(build_web.svg_inner(svg), '<symbol id="a"><path d="M0 0"/></symbol>')

    def test_sprite_without_svg_root_fails(self):
        with self.assertRaises(build_web.BuildError):
            build_web.svg_inner("<g/>")


if __name__ == "__main__":
    unittest.main()
