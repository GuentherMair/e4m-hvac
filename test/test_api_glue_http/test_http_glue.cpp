#include <unity.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "e4m/api/asset_pack.hpp"
#include "e4m/api/http_glue.hpp"
#include "e4m/api/log_source.hpp"
#include "e4m/api/snapshot.hpp"
#include "e4m/api/start.hpp"
#include "e4m/auth/session.hpp"
#include "e4m/ota/ports.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/system/reboot.hpp"
#include "e4m/logbus/bus.hpp"
#include "e4m/net/captive.hpp"
#include "e4m/types.hpp"

using namespace e4m;
using namespace e4m::api;

void setUp() {}
void tearDown() {}

namespace {

void check_sv(std::string_view expected, std::string_view actual) {
  TEST_ASSERT_EQUAL_UINT32(expected.size(), actual.size());
  if (!expected.empty()) {
    TEST_ASSERT_EQUAL_STRING_LEN(expected.data(), actual.data(),
                                 expected.size());
  }
}

// ---- asset pack -----------------------------------------------------------

struct Item {
  std::string path;
  uint8_t type;
  uint8_t flags;
  std::string data;
};

void put16(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(x & 0xFF);
  v.push_back((x >> 8) & 0xFF);
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
  put16(v, x & 0xFFFF);
  put16(v, x >> 16);
}

std::vector<uint8_t> build_pack(const std::vector<Item>& items) {
  std::vector<uint8_t> v = {'E', '4', 'M', 'A', 1, 0};
  put16(v, static_cast<uint32_t>(items.size()));
  size_t off = 8 + 16 * items.size();
  std::vector<std::pair<size_t, size_t>> p_pos, d_pos;
  for (const Item& it : items) {
    p_pos.push_back({off, it.path.size()});
    off += it.path.size();
  }
  for (const Item& it : items) {
    d_pos.push_back({off, it.data.size()});
    off += it.data.size();
  }
  for (size_t i = 0; i < items.size(); ++i) {
    put32(v, static_cast<uint32_t>(p_pos[i].first));
    put16(v, static_cast<uint32_t>(p_pos[i].second));
    v.push_back(items[i].type);
    v.push_back(items[i].flags);
    put32(v, static_cast<uint32_t>(d_pos[i].first));
    put32(v, static_cast<uint32_t>(d_pos[i].second));
  }
  for (const Item& it : items) v.insert(v.end(), it.path.begin(), it.path.end());
  for (const Item& it : items) v.insert(v.end(), it.data.begin(), it.data.end());
  return v;
}

std::vector<Item> sample_items() {
  return {{"/index.html", 0, 1, "<html>"},
          {"/assets/app.js", 1, 1, "console.log(1)"},
          {"/assets/app.css", 2, 0, "body{}"}};
}

bool opens(const std::vector<uint8_t>& blob) {
  AssetPack p;
  return p.open(blob.data(), blob.size());
}

void test_pack_opens_and_finds() {
  const auto blob = build_pack(sample_items());
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(blob.data(), blob.size()));
  TEST_ASSERT_EQUAL_UINT32(3, p.count());
  const Asset* a = p.find("/assets/app.js");
  TEST_ASSERT_NOT_NULL(a);
  check_sv("console.log(1)",
           std::string_view(reinterpret_cast<const char*>(a->data), a->size));
  TEST_ASSERT_TRUE(a->gzip);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AssetType::Js),
                        static_cast<int>(a->type));
  TEST_ASSERT_FALSE(p.find("/assets/app.css")->gzip);
  TEST_ASSERT_NULL(p.find("/assets/nope.js"));
  TEST_ASSERT_NULL(p.find(""));
}

void test_pack_root_maps_to_index() {
  const auto blob = build_pack(sample_items());
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(blob.data(), blob.size()));
  const Asset* root = p.find("/");
  TEST_ASSERT_NOT_NULL(root);
  check_sv("/index.html", root->path);
}

void test_pack_resolve_rules() {
  const auto blob = build_pack(sample_items());
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(blob.data(), blob.size()));
  // Exact asset, with or without the fallback flag.
  TEST_ASSERT_NOT_NULL(p.resolve({"/assets/app.js", false}));
  TEST_ASSERT_NOT_NULL(p.resolve({"/", false}));
  // Unknown asset path without fallback: 404.
  TEST_ASSERT_NULL(p.resolve({"/assets/other.js", false}));
  // SPA fallback: route-like paths get the index, file-like paths do not.
  const Asset* spa = p.resolve({"/settings", true});
  TEST_ASSERT_NOT_NULL(spa);
  check_sv("/index.html", spa->path);
  TEST_ASSERT_NOT_NULL(p.resolve({"/a/b/c", true}));
  TEST_ASSERT_NULL(p.resolve({"/favicon.ico", true}));
  TEST_ASSERT_NULL(p.resolve({"/x/y.map", true}));
  TEST_ASSERT_NOT_NULL(p.resolve({"/dir.d/route", true}));
}

void test_pack_without_index_resolves_nothing_for_fallback() {
  const auto blob = build_pack({{"/assets/a.js", 1, 0, "x"}});
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(blob.data(), blob.size()));
  TEST_ASSERT_NULL(p.resolve({"/", true}));
  TEST_ASSERT_NULL(p.resolve({"/page", true}));
}

void test_pack_rejects_corruption() {
  const auto good = build_pack(sample_items());
  TEST_ASSERT_TRUE(opens(good));

  AssetPack p;
  TEST_ASSERT_FALSE(p.open(nullptr, 0));
  TEST_ASSERT_FALSE(p.open(good.data(), 0));
  TEST_ASSERT_FALSE(p.open(good.data(), 7));
  // Every truncation is refused or opens cleanly; never reads out of range
  // (ASan would flag it).
  for (size_t n = 0; n < good.size(); ++n) {
    std::vector<uint8_t> cut(good.begin(), good.begin() + n);
    AssetPack q;
    if (q.open(cut.data(), cut.size())) {
      for (size_t i = 0; i < q.count(); ++i) {
        const Asset& a = q.at(i);
        TEST_ASSERT_TRUE(a.data + a.size <= cut.data() + cut.size());
      }
    }
  }
  auto bad = good;
  bad[0] = 'X';
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[4] = 2;  // version
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[5] = 1;  // reserved
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[6] = 0;  // count 0
  bad[7] = 0;
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[6] = 25;  // more than kAssetPackMaxEntries
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[8 + 6] = kAssetTypeCount;  // type out of range
  TEST_ASSERT_FALSE(opens(bad));
  bad = good;
  bad[8 + 7] = 2;  // unknown flag
  TEST_ASSERT_FALSE(opens(bad));
}

void test_pack_rejects_bad_paths_and_offsets() {
  TEST_ASSERT_FALSE(opens(build_pack({{"index.html", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a/../b", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a//b", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a b", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a?b", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a%2e", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a/", 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack(
      {{std::string("/") + std::string(96, 'a'), 0, 0, "x"}})));
  TEST_ASSERT_TRUE(opens(build_pack(
      {{std::string("/") + std::string(95, 'a'), 0, 0, "x"}})));
  TEST_ASSERT_FALSE(opens(build_pack({{"/a", 0, 0, "x"}, {"/a", 1, 0, "y"}})));

  auto blob = build_pack({{"/a", 0, 0, "xyz"}});
  blob[8 + 12] = 0xFF;  // data_len way beyond the blob
  blob[8 + 13] = 0xFF;
  TEST_ASSERT_FALSE(opens(blob));
  blob = build_pack({{"/a", 0, 0, "xyz"}});
  blob[8 + 8] = 0xFF;  // data_off beyond the blob
  blob[8 + 9] = 0xFF;
  blob[8 + 10] = 0xFF;
  blob[8 + 11] = 0xFF;
  TEST_ASSERT_FALSE(opens(blob));
}

void test_pack_failed_open_keeps_pack_empty() {
  const auto good = build_pack(sample_items());
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(good.data(), good.size()));
  auto bad = good;
  bad[0] = 'X';
  TEST_ASSERT_FALSE(p.open(bad.data(), bad.size()));
  TEST_ASSERT_EQUAL_UINT32(0, p.count());
  TEST_ASSERT_NULL(p.find("/index.html"));
}

void test_pack_full_capacity() {
  std::vector<Item> items;
  for (size_t i = 0; i < kAssetPackMaxEntries; ++i) {
    items.push_back({"/f" + std::to_string(i), 8, 0, "d"});
  }
  TEST_ASSERT_TRUE(opens(build_pack(items)));
  items.push_back({"/extra", 8, 0, "d"});
  TEST_ASSERT_FALSE(opens(build_pack(items)));
}

void test_etag_depends_on_bytes_and_formats() {
  const auto a = build_pack({{"/a", 0, 0, "one"}});
  const auto b = build_pack({{"/a", 0, 0, "two"}});
  AssetPack pa, pb;
  TEST_ASSERT_TRUE(pa.open(a.data(), a.size()));
  TEST_ASSERT_TRUE(pb.open(b.data(), b.size()));
  TEST_ASSERT_NOT_EQUAL(pa.at(0).etag, pb.at(0).etag);
  const EtagText t = format_etag(0x0123abcd);
  check_sv("\"0123abcd\"", t.view());
  TEST_ASSERT_EQUAL_CHAR('\0', t.buf[10]);
}

void test_etag_match_table() {
  const uint32_t e = 0xdeadbeef;
  TEST_ASSERT_TRUE(etag_matches("\"deadbeef\"", e));
  TEST_ASSERT_TRUE(etag_matches("W/\"deadbeef\"", e));
  TEST_ASSERT_TRUE(etag_matches("*", e));
  TEST_ASSERT_TRUE(etag_matches("\"1\", \"deadbeef\"", e));
  TEST_ASSERT_TRUE(etag_matches("\"1\",\"deadbeef\" ", e));
  TEST_ASSERT_TRUE(etag_matches("  \"deadbeef\"", e));
  TEST_ASSERT_FALSE(etag_matches("", e));
  TEST_ASSERT_FALSE(etag_matches("\"deadbeee\"", e));
  TEST_ASSERT_FALSE(etag_matches("deadbeef", e));
  TEST_ASSERT_FALSE(etag_matches("\"deadbeef", e));
  TEST_ASSERT_FALSE(etag_matches(",,,", e));
  TEST_ASSERT_FALSE(etag_matches("W/", e));
  TEST_ASSERT_FALSE(etag_matches("\"deadbeefdeadbeef\"", e));
}

void test_content_types() {
  for (uint8_t t = 0; t < kAssetTypeCount; ++t) {
    TEST_ASSERT_TRUE(content_type_of(static_cast<AssetType>(t)).size() > 3);
  }
  check_sv("text/html; charset=utf-8", content_type_of(AssetType::Html));
  check_sv("application/octet-stream", content_type_of(AssetType::Binary));
}

void test_looks_like_file() {
  TEST_ASSERT_TRUE(looks_like_file("/favicon.ico"));
  TEST_ASSERT_TRUE(looks_like_file("/a/b.js"));
  TEST_ASSERT_TRUE(looks_like_file("/.hidden"));
  TEST_ASSERT_FALSE(looks_like_file("/settings"));
  TEST_ASSERT_FALSE(looks_like_file("/a.b/c"));
  TEST_ASSERT_FALSE(looks_like_file("/"));
  TEST_ASSERT_FALSE(looks_like_file(""));
}

// ---- http helpers ---------------------------------------------------------

void test_status_lines() {
  struct C {
    uint16_t code;
    const char* line;
  };
  const C table[] = {
      {200, "200 OK"},
      {202, "202 Accepted"},
      {204, "204 No Content"},
      {302, "302 Found"},
      {304, "304 Not Modified"},
      {400, "400 Bad Request"},
      {401, "401 Unauthorized"},
      {403, "403 Forbidden"},
      {404, "404 Not Found"},
      {405, "405 Method Not Allowed"},
      {409, "409 Conflict"},
      {413, "413 Payload Too Large"},
      {429, "429 Too Many Requests"},
      {500, "500 Internal Server Error"},
      {503, "503 Service Unavailable"},
      // Never an empty or invalid line.
      {0, "500 Internal Server Error"},
      {418, "500 Internal Server Error"},
      {65535, "500 Internal Server Error"}};
  for (const C& c : table) check_sv(c.line, status_line(c.code));
}

void test_split_target() {
  Target t = split_target("/api/log?since=5");
  check_sv("/api/log", t.path);
  check_sv("since=5", t.query);
  t = split_target("/a");
  check_sv("/a", t.path);
  check_sv("", t.query);
  t = split_target("/a?");
  check_sv("/a", t.path);
  check_sv("", t.query);
  t = split_target("/a?b?c");
  check_sv("/a", t.path);
  check_sv("b?c", t.query);
  t = split_target("");
  check_sv("", t.path);
  t = split_target("/a#frag?x");
  check_sv("/a#frag", t.path);
}

void test_chunked_detection() {
  TEST_ASSERT_TRUE(has_chunked("chunked"));
  TEST_ASSERT_TRUE(has_chunked("Chunked"));
  TEST_ASSERT_TRUE(has_chunked("gzip, CHUNKED"));
  TEST_ASSERT_TRUE(has_chunked("identity,chunked ;x"));
  TEST_ASSERT_FALSE(has_chunked(""));
  TEST_ASSERT_FALSE(has_chunked("gzip"));
  TEST_ASSERT_FALSE(has_chunked("chunke"));
}

void test_interface_from_local_ip() {
  const uint8_t ap[4] = {192, 168, 4, 1};
  const uint8_t sta[4] = {192, 168, 1, 20};
  const uint8_t near_ap[4] = {192, 168, 4, 2};
  const uint8_t zero[4] = {0, 0, 0, 0};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Ap),
                        static_cast<int>(interface_for_local_ip(ap)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip(sta)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip(near_ap)));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip(zero)));
}

void test_interface_from_mapped_ipv6() {
  uint8_t a[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 4, 1};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Ap),
                        static_cast<int>(interface_for_local_ip6(a)));
  a[15] = 2;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip6(a)));
  // Not v4-mapped: never the AP, whatever the tail bytes say.
  uint8_t b[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFE, 192, 168, 4, 1};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip6(b)));
  uint8_t c[16] = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 4, 1};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip6(c)));
  uint8_t d[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 192, 168, 4, 1};
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip6(d)));
  uint8_t lo[16] = {};
  lo[15] = 1;  // ::1
  TEST_ASSERT_EQUAL_INT(static_cast<int>(Interface::Sta),
                        static_cast<int>(interface_for_local_ip6(lo)));
}

// tools/check.sh points E4M_WEB_BLOB at the blob tools/build_web.py --pack
// just wrote, so the C++ reader is checked against the real writer.
void test_build_web_blob_opens() {
  const char* path = std::getenv("E4M_WEB_BLOB");
  if (path == nullptr) TEST_IGNORE_MESSAGE("E4M_WEB_BLOB not set");
  FILE* f = std::fopen(path, "rb");
  TEST_ASSERT_NOT_NULL(f);
  std::vector<uint8_t> blob(65536);
  const size_t n = std::fread(blob.data(), 1, blob.size(), f);
  std::fclose(f);
  AssetPack p;
  TEST_ASSERT_TRUE(p.open(blob.data(), n));
  TEST_ASSERT_EQUAL_UINT32(3, p.count());
  for (const char* want : {"/index.html", "/assets/app.js", "/assets/app.css"}) {
    const Asset* a = p.find(want);
    TEST_ASSERT_NOT_NULL_MESSAGE(a, want);
    TEST_ASSERT_TRUE(a->gzip);
    TEST_ASSERT_EQUAL_HEX8(0x1F, a->data[0]);  // gzip magic
    TEST_ASSERT_EQUAL_HEX8(0x8B, a->data[1]);
  }
  const Asset* index = p.find("/");
  TEST_ASSERT_NOT_NULL(index);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AssetType::Html),
                        static_cast<int>(index->type));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AssetType::Js),
                        static_cast<int>(p.find("/assets/app.js")->type));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(AssetType::Css),
                        static_cast<int>(p.find("/assets/app.css")->type));
}

// The glue start headers are public: they must stay free of IDF includes
// (this file would not compile on the host otherwise).
void test_start_headers_are_pure() {
  Deps d;
  TEST_ASSERT_NULL(d.settings);
  TEST_ASSERT_NULL(d.net);
  TEST_ASSERT_NULL(d.ota);
  TEST_ASSERT_NULL(d.debug.apply);
  TEST_ASSERT_NULL(d.guard.lock);
  check_sv("", d.lang);  // empty: the blob decides
}

void test_format_u64() {
  char buf[24];
  struct C {
    uint64_t v;
    const char* s;
  };
  const C table[] = {{0, "0"},
                     {9, "9"},
                     {10, "10"},
                     {4096, "4096"},
                     {4294967295ull, "4294967295"},
                     {18446744073709551615ull, "18446744073709551615"}};
  for (const C& c : table) {
    const size_t n = format_u64(c.v, buf);
    check_sv(c.s, std::string_view(buf, n));
  }
}

void test_format_peer_ip4() {
  struct C {
    uint8_t ip[4];
    const char* s;
  };
  const C table[] = {{{0, 0, 0, 0}, "0.0.0.0"},
                     {{192, 168, 4, 2}, "192.168.4.2"},
                     {{10, 9, 100, 101}, "10.9.100.101"},
                     {{255, 255, 255, 255}, "255.255.255.255"}};
  for (const C& c : table) {
    char buf[kPeerTextMax];
    check_sv(c.s, std::string_view(buf, format_peer_ip4(c.ip, buf)));
  }
}

void test_format_peer_ip6() {
  struct C {
    uint8_t ip[16];
    const char* s;
  };
  const C table[] = {
      // v4-mapped (the dual stack listener): shown as the IPv4 peer.
      {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 168, 4, 2},
       "192.168.4.2"},
      {{0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x6F, 0x28, 0xFF, 0xFE, 0xAB, 0, 1},
       "fe80:0:0:0:26f:28ff:feab:1"},
      {{}, "0:0:0:0:0:0:0:0"},
      // Almost mapped: stays IPv6.
      {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFE, 1, 2, 3, 4},
       "0:0:0:0:0:fffe:102:304"},
      {{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 1, 2, 3, 4},
       "0:0:0:0:1:ffff:102:304"},
      {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF},
       "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"}};
  for (const C& c : table) {
    char buf[kPeerTextMax + 1];
    buf[kPeerTextMax] = '#';
    const size_t n = format_peer_ip6(c.ip, buf);
    TEST_ASSERT_TRUE(n <= kPeerTextMax);
    TEST_ASSERT_EQUAL_CHAR('#', buf[kPeerTextMax]);
    check_sv(c.s, std::string_view(buf, n));
  }
}

// ---- snapshot -------------------------------------------------------------

void test_snapshot_defaults_and_init() {
  Snapshot s;
  Limits l;
  l.min_c = 18;
  s.init("1.2.3", l);
  const StateSnapshot g = s.get();
  check_sv("1.2.3", g.sys.fw);
  TEST_ASSERT_EQUAL_UINT8(18, g.limits.min_c);
  TEST_ASSERT_FALSE(g.hvac.link);
  TEST_ASSERT_FALSE(g.hvac.have_settings);
  TEST_ASSERT_FALSE(g.hvac.stale);
  TEST_ASSERT_FALSE(g.env.present);
  TEST_ASSERT_FALSE(g.net.sta_up);
}

void test_snapshot_extended_latch_survives_a_limits_reload() {
  Snapshot s;
  s.init("1", Limits{});
  TEST_ASSERT_FALSE(s.get().limits.extended);
  TEST_ASSERT_TRUE(s.set_extended(true));   // changed
  TEST_ASSERT_FALSE(s.set_extended(true));  // same value, nothing to announce
  TEST_ASSERT_TRUE(s.get().limits.extended);
  Limits l;  // the settings-derived limits never carry the latch
  l.min_c = 20;
  l.max_c = 26;
  s.set_limits(l);
  const StateSnapshot g = s.get();
  TEST_ASSERT_EQUAL_UINT8(20, g.limits.min_c);
  TEST_ASSERT_EQUAL_UINT8(26, g.limits.max_c);
  TEST_ASSERT_TRUE(g.limits.extended);
  TEST_ASSERT_TRUE(s.set_extended(false));
  TEST_ASSERT_FALSE(s.get().limits.extended);
}

void test_snapshot_display_unit() {
  Snapshot s;
  TEST_ASSERT_FALSE(s.get().display_f);
  s.set_display_f(true);
  TEST_ASSERT_TRUE(s.get().display_f);
  s.set_limits(Limits{});  // a limits reload keeps the display unit
  TEST_ASSERT_TRUE(s.get().display_f);
  s.set_display_f(false);
  TEST_ASSERT_FALSE(s.get().display_f);
}

void test_snapshot_clock_format() {
  Snapshot s;
  TEST_ASSERT_FALSE(s.get().sys.clock_12h);
  s.set_clock_12h(true);
  s.set_setup(true);  // other writers of `sys` keep it
  TEST_ASSERT_TRUE(s.get().sys.clock_12h);
  s.set_clock_12h(false);
  TEST_ASSERT_FALSE(s.get().sys.clock_12h);
}

void test_snapshot_hvac_stale_rule() {
  Snapshot s;
  s.set_hvac_link(false);
  TEST_ASSERT_FALSE(s.get().hvac.stale);  // nothing known yet
  HvacSettings hs;
  hs.power = Power::On;
  hs.setpoint_c = 21.5f;
  s.set_hvac_link(true);
  s.set_hvac_settings(hs);
  StateSnapshot g = s.get();
  TEST_ASSERT_TRUE(g.hvac.link);
  TEST_ASSERT_TRUE(g.hvac.have_settings);
  TEST_ASSERT_FALSE(g.hvac.stale);
  TEST_ASSERT_EQUAL_FLOAT(21.5f, g.hvac.settings.setpoint_c);
  s.set_hvac_link(false);
  TEST_ASSERT_TRUE(s.get().hvac.stale);
  s.set_hvac_link(true);
  TEST_ASSERT_FALSE(s.get().hvac.stale);

  Snapshot t;
  HvacStatus st;
  st.operating = true;
  t.set_hvac_status(st);  // known data while the link is still down
  TEST_ASSERT_TRUE(t.get().hvac.stale);
  TEST_ASSERT_TRUE(t.get().hvac.have_status);
}

void test_snapshot_env() {
  Snapshot s;
  EnvReading r;
  r.t_c = 22.0f;
  s.set_env_reading(r);
  StateSnapshot g = s.get();
  TEST_ASSERT_TRUE(g.env.present);
  TEST_ASSERT_TRUE(g.env.have_reading);
  TEST_ASSERT_EQUAL_FLOAT(22.0f, g.env.reading.t_c);
  s.set_sensor_present({true, SensorKind::Bme688});
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::Bme688),
                        static_cast<int>(s.get().env.kind));
  TEST_ASSERT_FALSE(s.get().env.has_iaq);
  s.set_env_iaq(true);
  s.set_sensor_present({false, SensorKind::Bme688});
  g = s.get();
  TEST_ASSERT_TRUE(g.env.has_iaq);  // a build fact, not a sensor fact
  TEST_ASSERT_FALSE(g.env.present);
  TEST_ASSERT_FALSE(g.env.have_reading);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(SensorKind::None),
                        static_cast<int>(g.env.kind));
}

void test_snapshot_net() {
  Snapshot s;
  s.set_rssi(-40);  // ignored while down
  TEST_ASSERT_EQUAL_INT8(0, s.get().net.rssi);
  s.set_sta_up(0x0100A8C0, -55);
  StateSnapshot g = s.get();
  TEST_ASSERT_TRUE(g.net.sta_up);
  TEST_ASSERT_EQUAL_UINT32(0x0100A8C0, g.net.ip4);
  TEST_ASSERT_EQUAL_INT8(-55, g.net.rssi);
  s.set_rssi(-70);
  TEST_ASSERT_EQUAL_INT8(-70, s.get().net.rssi);
  s.set_ap(true);
  s.set_mqtt(true);
  g = s.get();
  TEST_ASSERT_TRUE(g.net.ap);
  TEST_ASSERT_TRUE(g.net.mqtt);
  s.set_sta_down();
  g = s.get();
  TEST_ASSERT_FALSE(g.net.sta_up);
  TEST_ASSERT_EQUAL_UINT32(0, g.net.ip4);
  TEST_ASSERT_TRUE(g.net.mqtt);  // independent facts
}

void test_snapshot_sys_and_ota() {
  Snapshot s;
  s.set_setup(true);
  s.set_ota(OtaState::Receiving, 42);
  StateSnapshot g = s.get();
  TEST_ASSERT_TRUE(g.sys.setup);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OtaState::Receiving),
                        static_cast<int>(g.sys.ota));
  TEST_ASSERT_EQUAL_UINT8(42, s.ota_percent());
  s.set_limits(Limits{20, 25, 0.5f, false, true});
  g = s.get();
  TEST_ASSERT_EQUAL_UINT8(20, g.limits.min_c);
  TEST_ASSERT_FALSE(g.limits.heat_supported);
  // init() keeps the rest.
  s.init("2.0", g.limits);
  TEST_ASSERT_TRUE(s.get().sys.setup);
}

// ---- log source -----------------------------------------------------------

struct Collect final : ILogVisitor {
  std::vector<LogLine> lines;
  std::vector<std::string> texts;
  void on_line(const LogLine& l) override {
    lines.push_back(l);
    texts.emplace_back(l.text);
  }
};

struct LockCount {
  int locks = 0;
  int unlocks = 0;
};

void test_bus_log_source() {
  logbus::Bus<> bus;
  LockCount lc;
  LogGuard guard{&lc, [](void* c) { ++static_cast<LockCount*>(c)->locks; },
                 [](void* c) { ++static_cast<LockCount*>(c)->unlocks; }};
  BusLogSource<logbus::Bus<>> src(bus, guard);
  TEST_ASSERT_EQUAL_UINT32(0, src.newest_seq());
  bus.log(logbus::Level::Info, "first", 1000);
  bus.log(logbus::Level::Error, "second", 2000);
  bus.log(logbus::Level::Debug, "dropped by the default filter", 3000);
  TEST_ASSERT_EQUAL_UINT32(2, src.newest_seq());

  Collect all;
  src.snapshot(0, all);
  TEST_ASSERT_EQUAL_UINT32(2, all.lines.size());
  check_sv("first", all.texts[0]);
  TEST_ASSERT_EQUAL_UINT32(1, all.lines[0].seq);
  TEST_ASSERT_EQUAL_UINT64(1000, all.lines[0].t_us);
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LogLevel::Info),
                        static_cast<int>(all.lines[0].level));
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LogLevel::Error),
                        static_cast<int>(all.lines[1].level));

  Collect tail;
  src.snapshot(1, tail);
  TEST_ASSERT_EQUAL_UINT32(1, tail.lines.size());
  check_sv("second", tail.texts[0]);
  TEST_ASSERT_EQUAL_INT(lc.locks, lc.unlocks);
  TEST_ASSERT_TRUE(lc.locks >= 4);
}

void test_bus_log_source_without_guard() {
  logbus::Bus<> bus;
  BusLogSource<logbus::Bus<>> src(bus, LogGuard{});
  bus.log(logbus::Level::Warn, "w", 1);
  Collect c;
  src.snapshot(0, c);
  TEST_ASSERT_EQUAL_UINT32(1, c.lines.size());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(LogLevel::Warn),
                        static_cast<int>(c.lines[0].level));
}

// ---- response headers -----------------------------------------------------

bool has_header(const HeaderPair* t, size_t n, std::string_view name,
                std::string_view value) {
  for (size_t i = 0; i < n; ++i) {
    if (t[i].name == name && t[i].value == value) return true;
  }
  return false;
}

void test_document_headers_are_the_documented_set() {
  const size_t n = sizeof kDocumentHeaders / sizeof kDocumentHeaders[0];
  TEST_ASSERT_EQUAL_UINT32(4, n);
  check_sv("default-src 'none'; script-src 'self'; style-src 'self'; "
           "img-src 'self' data:; connect-src 'self'; base-uri 'none'; "
           "frame-ancestors 'none'; form-action 'self'",
           kContentSecurityPolicy);
  TEST_ASSERT_TRUE(has_header(kDocumentHeaders, n, "Content-Security-Policy",
                              kContentSecurityPolicy));
  TEST_ASSERT_TRUE(has_header(kDocumentHeaders, n, "X-Frame-Options", "DENY"));
  TEST_ASSERT_TRUE(
      has_header(kDocumentHeaders, n, "Referrer-Policy", "no-referrer"));
  TEST_ASSERT_TRUE(
      has_header(kDocumentHeaders, n, "X-Content-Type-Options", "nosniff"));
  // Nothing that would let inline or injected code run.
  const std::string csp(kContentSecurityPolicy);
  for (const char* bad : {"unsafe-inline", "unsafe-eval", "*", "http:"}) {
    TEST_ASSERT_TRUE_MESSAGE(csp.find(bad) == std::string::npos, bad);
  }
  // The glue passes data() to C: every value must be NUL terminated.
  for (const HeaderPair& h : kDocumentHeaders) {
    TEST_ASSERT_EQUAL_CHAR(0, h.name.data()[h.name.size()]);
    TEST_ASSERT_EQUAL_CHAR(0, h.value.data()[h.value.size()]);
  }
}

void test_api_headers_carry_nosniff() {
  const size_t n = sizeof kApiHeaders / sizeof kApiHeaders[0];
  TEST_ASSERT_TRUE(
      has_header(kApiHeaders, n, "X-Content-Type-Options", "nosniff"));
  for (const HeaderPair& h : kApiHeaders) {
    TEST_ASSERT_EQUAL_CHAR(0, h.name.data()[h.name.size()]);
    TEST_ASSERT_EQUAL_CHAR(0, h.value.data()[h.value.size()]);
  }
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_pack_opens_and_finds);
  RUN_TEST(test_pack_root_maps_to_index);
  RUN_TEST(test_pack_resolve_rules);
  RUN_TEST(test_pack_without_index_resolves_nothing_for_fallback);
  RUN_TEST(test_pack_rejects_corruption);
  RUN_TEST(test_pack_rejects_bad_paths_and_offsets);
  RUN_TEST(test_pack_failed_open_keeps_pack_empty);
  RUN_TEST(test_pack_full_capacity);
  RUN_TEST(test_etag_depends_on_bytes_and_formats);
  RUN_TEST(test_etag_match_table);
  RUN_TEST(test_content_types);
  RUN_TEST(test_looks_like_file);
  RUN_TEST(test_status_lines);
  RUN_TEST(test_document_headers_are_the_documented_set);
  RUN_TEST(test_api_headers_carry_nosniff);
  RUN_TEST(test_split_target);
  RUN_TEST(test_chunked_detection);
  RUN_TEST(test_interface_from_local_ip);
  RUN_TEST(test_interface_from_mapped_ipv6);
  RUN_TEST(test_build_web_blob_opens);
  RUN_TEST(test_start_headers_are_pure);
  RUN_TEST(test_format_u64);
  RUN_TEST(test_format_peer_ip4);
  RUN_TEST(test_format_peer_ip6);
  RUN_TEST(test_snapshot_defaults_and_init);
  RUN_TEST(test_snapshot_extended_latch_survives_a_limits_reload);
  RUN_TEST(test_snapshot_display_unit);
  RUN_TEST(test_snapshot_clock_format);
  RUN_TEST(test_snapshot_hvac_stale_rule);
  RUN_TEST(test_snapshot_env);
  RUN_TEST(test_snapshot_net);
  RUN_TEST(test_snapshot_sys_and_ota);
  RUN_TEST(test_bus_log_source);
  RUN_TEST(test_bus_log_source_without_guard);
  return UNITY_END();
}
