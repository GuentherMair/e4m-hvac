#!/usr/bin/env python3
"""Build the embedded web UI: one language, minified, gzip -9, C++ assets.

    python3 tools/build_web.py --lang en --out build/web
    python3 tools/build_web.py --pack web.bin --pack-cpp web_blob.cpp

--pack / --pack-cpp write the single blob the firmware's api component links
(format: components/api/include/e4m/api/asset_pack.hpp).
Standard library only. Output is deterministic (no timestamps, sorted).
"""
import argparse
import dataclasses
import hashlib
import html
import json
import pathlib
import re
import struct
import sys
import zlib

REPO = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_BUDGET = 40 * 1024
DEFAULT_LIMIT = 24
LANG_RE = re.compile(r"^[a-z]{2,3}(-[a-z0-9]{2,8})*$")
BCP47_RE = re.compile(r"^[A-Za-z]{2,3}(-[A-Za-z0-9]{2,8})*$")
KEY_RE = re.compile(r"^[a-z0-9_]+(\.[a-z0-9_]+)+$")
PLACEHOLDER_RE = re.compile(r"\{(\d)\}")
CONTROL_RE = re.compile(r"[\x00-\x1f\x7f]")


class BuildError(Exception):
    pass


class BudgetError(BuildError):
    pass


# ---- string tables --------------------------------------------------------

@dataclasses.dataclass
class Table:
    code: str
    meta: dict
    strings: dict
    limits: dict


def _no_duplicates(pairs):
    out = {}
    for k, v in pairs:
        if k in out:
            raise BuildError(f"duplicate key '{k}'")
        out[k] = v
    return out


def parse_table(raw, code):
    """Validate the structure of a decoded table; value rules are separate."""
    if not isinstance(raw, dict):
        raise BuildError(f"{code}: table must be a JSON object")
    meta = raw.get("_meta")
    if not isinstance(meta, dict):
        raise BuildError(f"{code}: missing _meta object")
    name = meta.get("name")
    if not isinstance(name, str) or not name.strip() or len(name) > 32:
        raise BuildError(f"{code}: _meta.name must be a non-empty string")
    if meta.get("dir") not in ("ltr", "rtl"):
        raise BuildError(f"{code}: _meta.dir must be 'ltr' or 'rtl'")
    tag = meta.get("lang")
    if tag is not None and (not isinstance(tag, str) or not BCP47_RE.match(tag)):
        raise BuildError(f"{code}: _meta.lang is not a language tag")
    limits = raw.get("_limits", {})
    if not isinstance(limits, dict) or not all(
            isinstance(v, int) and not isinstance(v, bool) for v in limits.values()):
        raise BuildError(f"{code}: _limits must map keys to integers")
    strings = {}
    for k, v in raw.items():
        if k.startswith("_"):
            continue
        if not isinstance(v, str):
            raise BuildError(f"{code}: value of '{k}' is not a string")
        strings[k] = v
    return Table(code, dict(meta), strings, dict(limits))


def _value_problems(key, value, limit):
    out = []
    if value == "":
        out.append(f"'{key}': empty value")
    if CONTROL_RE.search(value):
        out.append(f"'{key}': control character in value")
    if "{" in PLACEHOLDER_RE.sub("", value) or "}" in PLACEHOLDER_RE.sub("", value):
        out.append(f"'{key}': bad placeholder (only {{0}}..{{9}} allowed)")
    if len(value) > limit:
        out.append(f"'{key}': length {len(value)} exceeds limit {limit}")
    return out


def check_base(en):
    errors = []
    for k, v in en.strings.items():
        if not KEY_RE.match(k):
            errors.append(f"'{k}': bad key (flat dotted lower-case names)")
        errors += _value_problems(k, v, en.limits.get(k, DEFAULT_LIMIT))
    for k, v in en.limits.items():
        if k not in en.strings:
            errors.append(f"_limits: unknown key '{k}'")
        elif v < 1:
            errors.append(f"_limits: '{k}' must be positive")
    return errors


def check_override(en, ov):
    errors, warnings = [], []
    for k in en.strings:
        if k not in ov.strings:
            errors.append(f"missing key '{k}'")
    for k in ov.strings:
        if k not in en.strings:
            warnings.append(f"extra key '{k}' (ignored)")
    if ov.limits:
        warnings.append("_limits in an override are ignored; English limits apply")
    for k, v in ov.strings.items():
        if k not in en.strings:
            continue
        errors += _value_problems(k, v, en.limits.get(k, DEFAULT_LIMIT))
        if sorted(PLACEHOLDER_RE.findall(v)) != sorted(PLACEHOLDER_RE.findall(en.strings[k])):
            errors.append(f"'{k}': placeholder mismatch with English")
    return errors, warnings


def merge(en, ov):
    strings = {k: ov.strings.get(k, v) for k, v in en.strings.items()}
    return Table(ov.code, dict(ov.meta), strings, dict(en.limits))


def _read_table(path, code):
    try:
        text = pathlib.Path(path).read_text(encoding="utf-8")
    except OSError as e:
        raise BuildError(f"{code}: cannot read {path}: {e.strerror}") from None
    try:
        raw = json.loads(text, object_pairs_hook=_no_duplicates)
    except (ValueError, BuildError) as e:
        raise BuildError(f"{code}: {path}: {e}") from None
    return parse_table(raw, code)


def check_lang_code(code):
    if not isinstance(code, str) or not LANG_RE.match(code):
        raise BuildError(f"bad language code '{code}'")


def load_merged(i18n_dir, lang):
    """English table overlaid with <lang>.json; returns (Table, warnings)."""
    check_lang_code(lang)
    i18n_dir = pathlib.Path(i18n_dir)
    en = _read_table(i18n_dir / "en.json", "en")
    problems = check_base(en)
    if problems:
        raise BuildError("en.json: " + "; ".join(problems))
    if lang == "en":
        return en, []
    path = i18n_dir / f"{lang}.json"
    if not path.is_file():
        raise BuildError(f"no translation file {path}")
    ov = _read_table(path, lang)
    errors, warnings = check_override(en, ov)
    if errors:
        raise BuildError(f"{lang}.json: " + "; ".join(errors))
    return merge(en, ov), [f"{lang}.json: {w}" for w in warnings]


def lang_from_ini(path):
    """custom_ui_lang from platformio.ini; en when absent or unreadable."""
    try:
        text = pathlib.Path(path).read_text(encoding="utf-8")
    except OSError:
        return "en"
    for line in text.splitlines():
        s = line.strip()
        if not s or s[0] in ";#":
            continue
        m = re.match(r"custom_ui_lang\s*[=:]\s*(.*)$", s)
        if m:
            return re.split(r"\s+[;#]", m.group(1))[0].strip() or "en"
    return "en"


# ---- JavaScript -----------------------------------------------------------

_PUNCT = sorted(
    ">>>= ... === !== **= <<= >>= >>> &&= ||= ??= => == != <= >= && || ?? ?. ++ -- += -= *= /= %= "
    "&= |= ^= << >> **".split(), key=lambda p: -len(p))
_REGEX_AFTER_WORDS = {"return", "typeof", "instanceof", "in", "of", "new", "delete", "void",
                      "throw", "case", "do", "else", "yield", "await"}
_NUM_RE = re.compile(
    r"0[xX][0-9a-fA-F_]+n?|0[bB][01_]+n?|0[oO][0-7_]+n?"
    r"|(?:\d[\d_]*\.?[\d_]*|\.\d[\d_]*)(?:[eE][+-]?\d+)?n?")
_ID_START = re.compile(r"[A-Za-z_$]|[^\x00-\x7f]")
_ID_PART = re.compile(r"[A-Za-z0-9_$]|[^\x00-\x7f]")


def _scan_string(src, i):
    q, j = src[i], i + 1
    while j < len(src):
        c = src[j]
        if c == "\\":
            j += 2
        elif c == q:
            return j + 1
        elif c == "\n":
            break
        else:
            j += 1
    raise BuildError("unterminated string literal")


def _scan_regex(src, i):
    j, in_class = i + 1, False
    while j < len(src):
        c = src[j]
        if c == "\n":
            break
        if c == "\\":
            j += 2
            continue
        if c == "[":
            in_class = True
        elif c == "]":
            in_class = False
        elif c == "/" and not in_class:
            j += 1
            while j < len(src) and _ID_PART.match(src[j]):
                j += 1
            return j
        j += 1
    raise BuildError("unterminated regular expression literal")


def _scan_template(src, i):
    j = i + 1
    while j < len(src):
        c = src[j]
        if c == "\\":
            j += 2
        elif c == "`":
            return j + 1
        elif c == "$" and src.startswith("${", j):
            end = None
            for kind, val in js_tokens(src, j + 2, nested=True):
                if kind == "end":
                    end = val
            if end is None:
                break
            j = end
        else:
            j += 1
    raise BuildError("unterminated template literal")


def js_tokens(src, i=0, nested=False):
    """Yield (kind, text). Kinds: ws nl lc bc str tpl re id num p (end)."""
    n, prev, depth = len(src), None, 0
    while i < n:
        c = src[i]
        if c in " \t\r\f\v":
            j = i
            while j < n and src[j] in " \t\r\f\v":
                j += 1
            yield "ws", src[i:j]
            i = j
            continue
        if c == "\n":
            yield "nl", c
            i += 1
            continue
        if src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            yield "lc", src[i:j]
            i = j
            continue
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            if j < 0:
                raise BuildError("unterminated block comment")
            yield "bc", src[i:j + 2]
            i = j + 2
            continue
        if c in "\"'":
            j = _scan_string(src, i)
            kind = "str"
        elif c == "`":
            j = _scan_template(src, i)
            kind = "tpl"
        elif c == "/":
            div = prev is not None and (
                prev[0] in ("num", "str", "tpl", "re")
                or (prev[0] == "id" and prev[1] not in _REGEX_AFTER_WORDS)
                or (prev[0] == "p" and prev[1] in (")", "]", "}", "++", "--")))
            if div:
                m = "/=" if src.startswith("/=", i) else "/"
                j, kind = i + len(m), "p"
            else:
                j, kind = _scan_regex(src, i), "re"
        elif _ID_START.match(c):
            j = i + 1
            while j < n and _ID_PART.match(src[j]):
                j += 1
            kind = "id"
        elif c.isdigit() or (c == "." and i + 1 < n and src[i + 1].isdigit()):
            j, kind = _NUM_RE.match(src, i).end(), "num"
        else:
            kind, j = "p", i + 1
            for p in _PUNCT:
                if src.startswith(p, i):
                    if p == "?." and i + 2 < n and src[i + 2].isdigit():
                        continue
                    j = i + len(p)
                    break
            if nested:
                if c == "{":
                    depth += 1
                elif c == "}":
                    if depth == 0:
                        yield "end", i + 1
                        return
                    depth -= 1
        text = src[i:j]
        yield kind, text
        prev = (kind, text)
        i = j
    if nested:
        raise BuildError("unterminated template expression")


def significant_tokens(src):
    return [t for t in js_tokens(src) if t[0] not in ("ws", "nl", "lc", "bc")]


def _isid(ch):
    return bool(_ID_PART.match(ch))


def _need_space(prev_kind, a, b):
    x, y = a[-1], b[0]
    if _isid(x) and _isid(y):
        return True
    if x in "+-" and y == x:
        return True
    if x == "/" and y in "/*":
        return True
    if x == "<" and y == "!":
        return True
    if x == "-" and y == ">":
        return True
    return prev_kind == "num" and y == "."


def minify_js(src):
    """Strip comments and blank space; tokens and ASI-relevant newlines stay."""
    out, last = [], None
    ws = nl = False
    for kind, text in js_tokens(src):
        if kind == "ws":
            ws = True
        elif kind == "nl":
            nl = True
        elif kind == "lc":
            pass
        elif kind == "bc":
            nl = nl or "\n" in text
            ws = True
        else:
            if last is not None:
                if nl and last[1][-1] not in "{([,;" and text[0] not in ")]},;":
                    out.append("\n")
                elif (ws or nl) and _need_space(last[0], last[1], text):
                    out.append(" ")
            out.append(text)
            last = (kind, text)
            ws = nl = False
    result = "".join(out)
    if significant_tokens(result) != significant_tokens(src):
        raise BuildError("JS minifier changed the token stream")
    return result


def strip_node_only(src):
    """Drop the marker line and the line after it (module.exports shim)."""
    return re.sub(r"^//#node-only\n[^\n]*\n?", "", src, flags=re.M)


# ---- CSS, HTML, SVG -------------------------------------------------------

def minify_css(src):
    parts, buf, i, n = [], [], 0, len(src)
    while i < n:
        c = src[i]
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            if j < 0:
                raise BuildError("unterminated CSS comment")
            buf.append(" ")
            i = j + 2
        elif c in "\"'":
            try:
                j = _scan_string(src, i)
            except BuildError:
                raise BuildError("unterminated CSS string") from None
            parts.append((False, "".join(buf)))
            buf = []
            parts.append((True, src[i:j]))
            i = j
        else:
            buf.append(c)
            i += 1
    parts.append((False, "".join(buf)))
    out = []
    for literal, text in parts:
        if not literal:
            text = re.sub(r"\s+", " ", text)
            text = re.sub(r"\s*([{};,])\s*", r"\1", text)
            text = re.sub(r":\s+", ":", text)
            text = re.sub(r"\(\s+", "(", text)
            text = re.sub(r"\s+\)", ")", text)
            text = text.replace(";}", "}")
        out.append(text)
    return "".join(out).strip()


def minify_html(src):
    src = re.sub(r"<!--.*?-->", "", src, flags=re.S)
    src = re.sub(r">\s+<", "><", src)
    return re.sub(r"\s*\n\s*", " ", src).strip()


def svg_inner(svg):
    svg = re.sub(r"<\?xml.*?\?>", "", svg, flags=re.S)
    svg = re.sub(r"<!--.*?-->", "", svg, flags=re.S)
    m = re.search(r"<svg\b[^>]*>(.*)</svg>", svg, flags=re.S)
    if not m:
        raise BuildError("icons.svg has no <svg> root")
    return re.sub(r">\s+<", "><", m.group(1)).strip()


# ---- assembly --------------------------------------------------------------

@dataclasses.dataclass
class Asset:
    name: str
    path: str
    content_type: str
    raw: bytes
    gz: bytes = b""
    etag: str = ""


@dataclasses.dataclass
class BuildResult:
    lang: str
    meta: dict
    assets: list
    warnings: list
    budget: object = None

    @property
    def total_gz(self):
        return sum(len(a.gz) for a in self.assets)


def gzip_det(data):
    """gzip -9 with a fixed header (mtime 0, XFL 2, OS unix)."""
    comp = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    body = comp.compress(data) + comp.flush()
    head = b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\x03"
    tail = (zlib.crc32(data) & 0xFFFFFFFF).to_bytes(4, "little") + \
        (len(data) & 0xFFFFFFFF).to_bytes(4, "little")
    return head + body + tail


def _render_index(template, table, icons):
    def sub(m):
        name = m.group(1)
        if name == "lang":
            return html.escape(table.meta.get("lang") or table.code, quote=True)
        if name == "dir":
            return table.meta["dir"]
        if name == "icons":
            return icons
        if name == "i18n":
            js = json.dumps(table.strings, ensure_ascii=False, separators=(",", ":"), sort_keys=True)
            return js.replace("<", "\\u003c").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")
        if name.startswith("t:"):
            key = name[2:]
            if key not in table.strings:
                raise BuildError(f"index.html uses unknown string key '{key}'")
            return html.escape(table.strings[key], quote=True)
        raise BuildError(f"index.html: unknown placeholder '{{{{{name}}}}}'")
    return re.sub(r"\{\{([^{}]+)\}\}", sub, template)


def _read(path):
    try:
        return pathlib.Path(path).read_text(encoding="utf-8")
    except OSError as e:
        raise BuildError(f"cannot read {path}: {e.strerror}") from None


def build(lang, web_dir=None, budget=DEFAULT_BUDGET):
    web = pathlib.Path(web_dir) if web_dir else REPO / "web"
    table, warnings = load_merged(web / "i18n", lang)
    src = web / "src"
    js_src = "\n".join(strip_node_only(_read(src / f)) for f in ("temp.js", "util.js", "app.js"))
    js = "(()=>{'use strict';" + minify_js(js_src) + "\n})();"
    css = minify_css(_read(src / "app.css"))
    page = _render_index(minify_html(_read(src / "index.html")), table, svg_inner(_read(src / "icons.svg")))
    assets = [
        Asset("index.html", "/", "text/html; charset=utf-8", page.encode("utf-8")),
        Asset("app.css", "/assets/app.css", "text/css; charset=utf-8", css.encode("utf-8")),
        Asset("app.js", "/assets/app.js", "application/javascript; charset=utf-8", js.encode("utf-8")),
    ]
    for a in assets:
        a.gz = gzip_det(a.raw)
        a.etag = '"' + hashlib.sha256(a.gz).hexdigest()[:16] + '"'
    assets.sort(key=lambda a: a.path)
    result = BuildResult(lang, table.meta, assets, warnings, budget)
    if budget is not None and result.total_gz > budget:
        raise BudgetError(f"total {result.total_gz} bytes gzipped exceeds budget {budget}")
    return result


# ---- outputs ---------------------------------------------------------------

def _cpp_bytes(data):
    rows = []
    for i in range(0, len(data), 16):
        rows.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]))
    return ",\n".join(rows)


def _cpp_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def gen_hpp():
    return """// Generated by tools/build_web.py. Do not edit.
#pragma once

#include <cstddef>
#include <cstdint>

namespace e4m::web {

// data is gzip (Content-Encoding: gzip); etag includes its double quotes.
struct WebAsset {
  const char* path;
  const char* content_type;
  const uint8_t* data;
  size_t size;
  const char* etag;
};

extern const WebAsset kWebAssets[];
extern const size_t kWebAssetCount;

}  // namespace e4m::web
"""


def gen_cpp(assets):
    out = ['// Generated by tools/build_web.py. Do not edit.', '#include "web_assets.hpp"', "",
           "namespace e4m::web {", "namespace {"]
    for i, a in enumerate(assets):
        out.append(f"// {a.path}")
        out.append(f"const uint8_t kData{i}[] = {{\n{_cpp_bytes(a.gz)}}};")
    out += ["}  // namespace", "", "const WebAsset kWebAssets[] = {"]
    for i, a in enumerate(assets):
        out.append(f"    {{{_cpp_str(a.path)}, {_cpp_str(a.content_type)}, kData{i}, {len(a.gz)}, "
                   f"{_cpp_str(a.etag)}}},")
    out += ["};", "", "const size_t kWebAssetCount = sizeof(kWebAssets) / sizeof(kWebAssets[0]);", "",
            "}  // namespace e4m::web", ""]
    return "\n".join(out)


# ---- firmware blob (asset_pack.hpp) -----------------------------------------

PACK_MAX_ENTRIES = 24
PACK_PATH_MAX = 96
PACK_TYPES = {".html": 0, ".js": 1, ".css": 2, ".svg": 3, ".png": 4, ".ico": 5,
              ".json": 6, ".woff2": 7, ".txt": 8}
PACK_BINARY = 9


def _pack_path(a):
    """The firmware names the index page /index.html, not /."""
    path = "/index.html" if a.path == "/" else a.path
    ok = (2 <= len(path) <= PACK_PATH_MAX and path[0] == "/" and path[-1] != "/"
          and all(0x21 <= ord(c) <= 0x7E and c not in "?#%\\" for c in path)
          and ".." not in path and "//" not in path)
    if not ok:
        raise BuildError(f"'{a.path}' is not a valid firmware asset path")
    return path


def pack_blob(assets):
    """All integers little endian; entries sorted by path; gzip data."""
    if not 0 < len(assets) <= PACK_MAX_ENTRIES:
        raise BuildError(f"{len(assets)} assets, firmware holds 1..{PACK_MAX_ENTRIES}")
    items = sorted(((_pack_path(a), a) for a in assets), key=lambda t: t[0])
    if len({p for p, _ in items}) != len(items):
        raise BuildError("duplicate asset path")
    head = 8 + 16 * len(items)
    paths = [p.encode("ascii") for p, _ in items]
    p_off, d_off = head, head + sum(len(p) for p in paths)
    table = []
    for path, (_, a) in zip(paths, items):
        ext = pathlib.PurePosixPath(path.decode()).suffix.lower()
        table.append(struct.pack("<IHBBII", p_off, len(path), PACK_TYPES.get(ext, PACK_BINARY),
                                 1, d_off, len(a.gz)))
        p_off += len(path)
        d_off += len(a.gz)
    return (b"E4MA" + struct.pack("<BBH", 1, 0, len(items)) + b"".join(table)
            + b"".join(paths) + b"".join(a.gz for _, a in items))


def pack_cpp(blob, lang):
    rows = ["    " + ", ".join(f"0x{b:02x}" for b in blob[i:i + 24]) + ","
            for i in range(0, len(blob), 24)]
    return ("// Generated by tools/build_web.py. Do not edit.\n"
            '#include "web_blob.hpp"\n\n'
            "namespace e4m::api {\n\n"
            "const uint8_t kWebBlob[] = {\n" + "\n".join(rows)
            + "\n};\nconst size_t kWebBlobSize = sizeof kWebBlob;\n"
            f'const char kWebLang[] = "{lang}";\n\n'
            "}  // namespace e4m::api\n")


def _write_if_changed(path, data):
    if isinstance(data, str):
        data = data.encode("utf-8")
    path = pathlib.Path(path)
    if path.exists() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def write_outputs(result, out_dir):
    out = pathlib.Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    manifest = {
        "lang": result.lang,
        "total_gz": result.total_gz,
        "assets": [{"path": a.path, "file": a.name + ".gz", "content_type": a.content_type,
                    "size": len(a.gz), "etag": a.etag} for a in result.assets],
    }
    for a in result.assets:
        _write_if_changed(out / (a.name + ".gz"), a.gz)
    _write_if_changed(out / "web_assets.hpp", gen_hpp())
    _write_if_changed(out / "web_assets.cpp", gen_cpp(result.assets))
    _write_if_changed(out / "manifest.json", json.dumps(manifest, indent=2, sort_keys=True) + "\n")


def report(result, baseline):
    """Size table; with a baseline (English build) adds the delta columns."""
    base = {a.path: len(a.gz) for a in baseline.assets} if baseline else None
    head = f"{'asset':<28}{'raw':>9}{'gzip':>9}"
    head += f"{'en gzip':>10}{'delta':>8}" if base else ""
    lines = [f"web build, language '{result.lang}'", head]

    def row(label, raw, gz, ref):
        s = f"{label:<28}{raw:>9}{gz:>9}"
        return s + (f"{ref:>10}{gz - ref:>+8}" if base else "")

    for a in result.assets:
        lines.append(row(f"{a.name} ({a.path})", len(a.raw), len(a.gz), base[a.path] if base else 0))
    lines.append(row("total", sum(len(a.raw) for a in result.assets), result.total_gz,
                     baseline.total_gz if baseline else 0))
    if result.budget is not None:
        lines.append(f"budget {result.budget} bytes gzipped: "
                     f"{result.budget - result.total_gz} left")
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--lang", help="language code (default: custom_ui_lang, else en)")
    ap.add_argument("--out", default=str(REPO / "build/web"))
    ap.add_argument("--ini", default=str(REPO / "platformio.ini"))
    ap.add_argument("--web-dir", default=str(REPO / "web"))
    ap.add_argument("--budget", type=int, default=DEFAULT_BUDGET,
                    help="max total gzipped bytes (default %(default)s)")
    ap.add_argument("--pack", metavar="FILE", help="also write the firmware asset blob")
    ap.add_argument("--pack-cpp", metavar="FILE",
                    help="also write the blob as C++ (kWebBlob, kWebBlobSize, kWebLang)")
    args = ap.parse_args(argv)
    try:
        lang = args.lang or lang_from_ini(args.ini)
        result = build(lang, args.web_dir, args.budget)
        baseline = build("en", args.web_dir, None) if lang != "en" else None
        blob = pack_blob(result.assets) if args.pack or args.pack_cpp else None
        write_outputs(result, args.out)
        if args.pack:
            _write_if_changed(args.pack, blob)
        if args.pack_cpp:
            _write_if_changed(args.pack_cpp, pack_cpp(blob, result.lang))
    except BuildError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    for w in result.warnings:
        print(f"warning: {w}", file=sys.stderr)
    print(report(result, baseline))
    return 0


if __name__ == "__main__":
    sys.exit(main())
