"""The firmware asset blob (components/api/include/e4m/api/asset_pack.hpp).

`parse_blob` is an independent reader of the documented format that applies
the same acceptance rules as AssetPack::open().
"""
import gzip
import struct
import subprocess
import sys
import unittest

from webtest_common import REPO, TOOLS, build_web, tmp_dir

MAX_ENTRIES = 24
PATH_MAX = 96
TYPE_HTML, TYPE_JS, TYPE_CSS = 0, 1, 2


def parse_blob(blob):
    assert blob[:4] == b"E4MA", "magic"
    version, zero, count = struct.unpack_from("<BBH", blob, 4)
    assert (version, zero) == (1, 0), "version"
    assert 0 < count <= MAX_ENTRIES, "count"
    assert len(blob) >= 8 + 16 * count
    out, seen = [], set()
    for i in range(count):
        p_off, p_len, kind, flags, d_off, d_len = struct.unpack_from(
            "<IHBBII", blob, 8 + 16 * i)
        assert kind < 10 and flags & ~1 == 0
        assert p_off + p_len <= len(blob) and d_off + d_len <= len(blob)
        path = blob[p_off:p_off + p_len].decode("ascii")
        assert 2 <= len(path) <= PATH_MAX and path[0] == "/", path
        assert all(0x21 <= ord(c) <= 0x7E and c not in '?#%\\' for c in path)
        assert ".." not in path and "//" not in path and path[-1] != "/"
        assert path not in seen
        seen.add(path)
        out.append((path, kind, bool(flags & 1), blob[d_off:d_off + d_len]))
    return out


class PackFormat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.result = build_web.build("en")
        cls.blob = build_web.pack_blob(cls.result.assets)
        cls.entries = parse_blob(cls.blob)

    def test_paths_use_the_index_page_name(self):
        self.assertEqual([e[0] for e in self.entries],
                         ["/assets/app.css", "/assets/app.js", "/index.html"])

    def test_types_follow_the_extension(self):
        kinds = {e[0]: e[1] for e in self.entries}
        self.assertEqual(kinds["/index.html"], TYPE_HTML)
        self.assertEqual(kinds["/assets/app.js"], TYPE_JS)
        self.assertEqual(kinds["/assets/app.css"], TYPE_CSS)

    def test_every_entry_is_the_gzip_of_its_asset(self):
        by_path = {("/index.html" if a.path == "/" else a.path): a
                   for a in self.result.assets}
        for path, _, gz, data in self.entries:
            with self.subTest(path):
                self.assertTrue(gz)
                self.assertEqual(data, by_path[path].gz)
                self.assertEqual(gzip.decompress(data), by_path[path].raw)

    def test_blob_is_deterministic(self):
        again = build_web.pack_blob(build_web.build("en").assets)
        self.assertEqual(self.blob, again)

    def test_no_padding_or_trailing_bytes(self):
        end = 8 + 16 * len(self.entries) + sum(
            len(e[0]) + len(e[3]) for e in self.entries)
        self.assertEqual(len(self.blob), end)

    def test_rejects_a_path_the_firmware_would_refuse(self):
        bad = build_web.Asset("x", "/bad path", "text/plain", b"x", b"x", '"e"')
        with self.assertRaises(build_web.BuildError):
            build_web.pack_blob([bad])

    def test_rejects_more_entries_than_the_firmware_holds(self):
        many = [build_web.Asset(f"a{i}", f"/assets/a{i}.js", "text/javascript",
                                b"x", b"x", '"e"') for i in range(MAX_ENTRIES + 1)]
        with self.assertRaises(build_web.BuildError):
            build_web.pack_blob(many)

    def test_cpp_wrapper_declares_the_linked_symbols(self):
        cpp = build_web.pack_cpp(self.blob, "en")
        self.assertIn('#include "web_blob.hpp"', cpp)
        self.assertIn("const uint8_t kWebBlob[] = {", cpp)
        self.assertIn("const size_t kWebBlobSize = sizeof kWebBlob;", cpp)
        self.assertIn('const char kWebLang[] = "en";', cpp)
        self.assertIn("namespace e4m::api {", cpp)
        first = cpp.split("kWebBlob[] = {\n", 1)[1].split(",")[0].strip()
        self.assertEqual(first, "0x45")  # 'E'


class PackCli(unittest.TestCase):
    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(TOOLS / "build_web.py"), *args],
                              capture_output=True, text=True)

    def test_writes_blob_and_cpp(self):
        d = tmp_dir(self)
        r = self.run_tool("--lang", "en", "--out", str(d / "web"), "--pack",
                          str(d / "web.bin"), "--pack-cpp", str(d / "blob.cpp"))
        self.assertEqual(r.returncode, 0, r.stderr)
        blob = (d / "web.bin").read_bytes()
        self.assertEqual(len(parse_blob(blob)), 3)
        self.assertIn(", ".join("0x%02x" % b for b in blob[:8]),
                      (d / "blob.cpp").read_text())

    def test_pack_cpp_alone_works_and_is_rewritten_only_when_changed(self):
        d = tmp_dir(self)
        out = d / "blob.cpp"
        args = ("--lang", "en", "--out", str(d / "web"), "--pack-cpp", str(out))
        self.assertEqual(self.run_tool(*args).returncode, 0)
        mtime = out.stat().st_mtime_ns
        self.assertEqual(self.run_tool(*args).returncode, 0)
        self.assertEqual(out.stat().st_mtime_ns, mtime)

    def test_failed_build_leaves_no_pack(self):
        d = tmp_dir(self)
        r = self.run_tool("--lang", "xx", "--out", str(d / "web"), "--pack",
                          str(d / "web.bin"))
        self.assertEqual(r.returncode, 1)
        self.assertFalse((d / "web.bin").exists())


if __name__ == "__main__":
    unittest.main()
