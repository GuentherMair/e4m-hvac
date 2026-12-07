#!/usr/bin/env python3
"""Validate every web/i18n/*.json against en.json.

Checks key coverage, placeholder parity, length limits and _meta, including
the text direction. Extra keys are reported as warnings. Exit status 1 when any
language has an error.
"""
import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import build_web  # noqa: E402

# Primary subtags written right to left; every other table must say ltr.
RTL_LANGS = ("ar", "fa", "he", "ur")


def check_direction(table):
    """Errors when _meta.dir does not match the language."""
    want = "rtl" if table.code.split("-")[0] in RTL_LANGS else "ltr"
    got = table.meta["dir"]
    if got == want:
        return []
    return [f"_meta.dir is '{got}' but '{table.code}' needs '{want}' "
            f"(right-to-left: {', '.join(RTL_LANGS)})"]


def check_dir(i18n_dir):
    """Returns {code: (errors, warnings)} for en and every override."""
    i18n_dir = pathlib.Path(i18n_dir)
    results = {}
    try:
        en = build_web._read_table(i18n_dir / "en.json", "en")
        results["en"] = (build_web.check_base(en) + check_direction(en), [])
    except build_web.BuildError as e:
        return {"en": ([str(e)], [])}
    for path in sorted(i18n_dir.glob("*.json")):
        code = path.stem
        if code == "en":
            continue
        try:
            build_web.check_lang_code(code)
            ov = build_web._read_table(path, code)
        except build_web.BuildError as e:
            results[code] = ([str(e)], [])
            continue
        errors, warnings = build_web.check_override(en, ov)
        results[code] = (errors + check_direction(ov), warnings)
    return results


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--i18n-dir", default=str(build_web.REPO / "web/i18n"))
    args = ap.parse_args(argv)
    results = check_dir(args.i18n_dir)
    failed = False
    for code, (errors, warnings) in results.items():
        state = "FAIL" if errors else "ok"
        print(f"{code}: {state} ({len(errors)} errors, {len(warnings)} warnings)")
        for e in errors:
            print(f"  error: {e}")
        for w in warnings:
            print(f"  warning: {w}")
        failed = failed or bool(errors)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
