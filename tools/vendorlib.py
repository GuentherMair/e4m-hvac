"""Fetch a pinned Bosch release archive into vendor/<name>/ (never committed).

Only whitelisted archive members are written, and the key files are checked
against pinned SHA-256 digests, so a changed upstream archive fails loudly.
"""
import hashlib
import io
import os
import shutil
import ssl
import subprocess
import sys
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _download(url):
    try:
        ctx = ssl.create_default_context()
        try:
            import certifi  # optional; some macOS Pythons ship no CA bundle
            ctx = ssl.create_default_context(cafile=certifi.where())
        except ImportError:
            pass
        with urllib.request.urlopen(url, timeout=60, context=ctx) as r:
            return r.read()
    except (ssl.SSLError, urllib.error.URLError, OSError) as exc:
        print("urllib failed (%s), trying curl" % exc, file=sys.stderr)
        return subprocess.run(
            ["curl", "-fsSL", "--max-time", "120", url],
            check=True, stdout=subprocess.PIPE).stdout


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _verified(dest, pins):
    return all(
        os.path.isfile(os.path.join(dest, rel))
        and _sha256(os.path.join(dest, rel)) == digest
        for rel, digest in pins.items())


def fetch(name, url, top, files, trees, pins):
    """files: {archive path under top: dest path}; trees: {archive dir under
    top: dest dir}; pins: {dest path: sha256}."""
    dest = os.path.join(ROOT, "vendor", name)
    if _verified(dest, pins):
        print("vendor/%s: up to date" % name)
        return 0

    print("vendor/%s: fetching %s" % (name, url))
    zf = zipfile.ZipFile(io.BytesIO(_download(url)))
    members = {m.filename: m for m in zf.infolist() if not m.is_dir()}
    prefix = next(iter(members)).split("/", 1)[0] + "/"

    shutil.rmtree(dest, ignore_errors=True)
    wanted = {prefix + top + src: out for src, out in files.items()}
    for tree, out_dir in trees.items():
        base = prefix + top + tree.rstrip("/") + "/"
        for member in members:
            if member.startswith(base):
                wanted[member] = out_dir + "/" + member[len(base):]
    missing = [m for m in wanted if m not in members]
    if missing:
        print("vendor/%s: archive lacks %s" % (name, missing), file=sys.stderr)
        return 1

    for member, out in wanted.items():
        target = os.path.join(dest, out)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with zf.open(members[member]) as src, open(target, "wb") as dst:
            shutil.copyfileobj(src, dst)

    bad = [rel for rel, digest in pins.items()
           if _sha256(os.path.join(dest, rel)) != digest]
    if bad:
        shutil.rmtree(dest, ignore_errors=True)
        print("vendor/%s: digest mismatch for %s" % (name, bad), file=sys.stderr)
        return 1
    print("vendor/%s: ok (%d files)" % (name, len(wanted)))
    return 0
