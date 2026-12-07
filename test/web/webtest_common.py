"""Shared helpers for the web tool tests (not a test module itself)."""
import json
import pathlib
import shutil
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parents[2]
TOOLS = REPO / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import build_web  # noqa: E402


def tmp_dir(testcase):
    d = pathlib.Path(tempfile.mkdtemp(prefix="e4m-web-"))
    testcase.addCleanup(shutil.rmtree, d, True)
    return d


def en_table():
    return json.loads((REPO / "web/i18n/en.json").read_text(encoding="utf-8"))


def pending_keys():
    """Keys the translations may still lack (i18n_pending_keys.txt)."""
    path = pathlib.Path(__file__).with_name("i18n_pending_keys.txt")
    lines = (x.strip() for x in path.read_text(encoding="utf-8").splitlines())
    return {x for x in lines if x and not x.startswith("#")}


def make_web_copy(testcase, extra_lang=None, translations=True):
    """Copy web/ to a temp dir; optionally add an override language file."""
    root = tmp_dir(testcase)
    shutil.copytree(REPO / "web", root / "web")
    if not translations:
        for path in (root / "web/i18n").glob("*.json"):
            if path.stem != "en":
                path.unlink()
    if extra_lang:
        code, table = extra_lang
        (root / "web/i18n" / f"{code}.json").write_text(
            json.dumps(table, ensure_ascii=False, indent=1), encoding="utf-8")
    return root / "web"


def override_of(en, name="Deutsch", direction="ltr", **changes):
    """Full-coverage override of en: every value gets a suffix-free copy."""
    t = {k: v for k, v in en.items()}
    t["_meta"] = {"name": name, "dir": direction}
    for k, v in changes.items():
        t[k.replace("__", ".")] = v
    return t
