#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "e4m/json/json.hpp"
#include "test_util.hpp"

using namespace e4m::json;

namespace {

// ---- random document model ---------------------------------------------

enum class K { Null, Bool, Int, Uint, Float, String, Array, Object };

struct Node {
  K kind = K::Null;
  bool b = false;
  int64_t i = 0;
  uint64_t u = 0;
  float f = 0;
  uint8_t decimals = 1;
  std::string s;
  std::vector<std::string> keys;  // objects only, unique
  std::vector<Node> kids;
};

const char* const kPieces[] = {
    "a",  "Z",  "0",  " ",  "\"", "\\", "/",  "\n", "\t", "\r", "\b", "\f",
    "\x01", "\x1f", "\x7f", "{", "}", "[", "]", ":",  ",",  "u",
    "\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xE6\x97\xA5",
    "\xEF\xBF\xBF", "\xF4\x8F\xBF\xBF", "\xC2\x80",
};

std::string random_string(Rng& rng, size_t max_pieces) {
  std::string s;
  const size_t n = rng.below(static_cast<uint32_t>(max_pieces) + 1);
  for (size_t k = 0; k < n; ++k) {
    s += kPieces[rng.below(sizeof kPieces / sizeof kPieces[0])];
  }
  if (rng.chance(3)) s += std::string(1, '\0');
  return s;
}

Node random_node(Rng& rng, int depth) {
  Node n;
  const uint32_t pick = rng.below(depth >= 4 ? 6 : 8);
  n.kind = static_cast<K>(pick);
  switch (n.kind) {
    case K::Null: break;
    case K::Bool: n.b = rng.chance(50); break;
    case K::Int: {
      const uint32_t shape = rng.below(4);
      n.i = static_cast<int64_t>(rng.next());
      if (shape == 0) n.i %= 100;
      if (shape == 1) n.i %= 1000000;
      if (shape == 2) n.i = rng.chance(50) ? INT64_MIN : INT64_MAX;
      break;
    }
    case K::Uint: {
      // Hoisted: argument evaluation order differs between compilers.
      const uint32_t shift = rng.below(64);
      n.u = rng.chance(10) ? UINT64_MAX : rng.next() >> shift;
      break;
    }
    case K::Float: {
      n.decimals = static_cast<uint8_t>(rng.below(7));
      const double mag = std::pow(10.0, static_cast<double>(rng.below(7)) - 2);
      const double unit = static_cast<double>(rng.below(2000001)) / 1e6 - 1.0;
      n.f = static_cast<float>(unit * mag);
      break;
    }
    case K::String: n.s = random_string(rng, 8); break;
    case K::Array: {
      const uint32_t count = rng.below(5);
      for (uint32_t k = 0; k < count; ++k) {
        n.kids.push_back(random_node(rng, depth + 1));
      }
      break;
    }
    case K::Object: {
      const uint32_t count = rng.below(5);
      for (uint32_t k = 0; k < count; ++k) {
        // The index keeps keys unique even when the random part repeats.
        n.keys.push_back(std::to_string(k) + random_string(rng, 3));
        n.kids.push_back(random_node(rng, depth + 1));
      }
      break;
    }
  }
  return n;
}

void emit(Writer& w, const Node& n) {
  switch (n.kind) {
    case K::Null: w.null(); break;
    case K::Bool: w.value(n.b); break;
    case K::Int: w.value(n.i); break;
    case K::Uint: w.value(n.u); break;
    case K::Float: w.value(n.f, n.decimals); break;
    case K::String: w.value(std::string_view(n.s)); break;
    case K::Array:
      w.begin_array();
      for (const Node& k : n.kids) emit(w, k);
      w.end_array();
      break;
    case K::Object:
      w.begin_object();
      for (size_t k = 0; k < n.kids.size(); ++k) {
        w.key(n.keys[k]);
        emit(w, n.kids[k]);
      }
      w.end_object();
      break;
  }
}

size_t count_tokens(const Node& n) {
  size_t t = 1;
  for (const Node& k : n.kids) t += count_tokens(k);
  return t + n.keys.size();
}

bool same(const Node& n, const Value& v) {
  switch (n.kind) {
    case K::Null: return v.is_null();
    case K::Bool: return v.as_bool() == std::optional<bool>(n.b);
    case K::Int: {
      const auto got = v.as_int64();
      return got.has_value() && *got == n.i;
    }
    case K::Uint: {
      // Values above INT64_MAX are numbers, but not readable as int64.
      if (n.u > static_cast<uint64_t>(INT64_MAX)) {
        return v.is_number() && !v.as_int64().has_value();
      }
      const auto got = v.as_int64();
      return got.has_value() && static_cast<uint64_t>(*got) == n.u;
    }
    case K::Float: {
      const auto got = v.as_double();
      if (!got) return false;
      // Printed value is within half a unit of the last place, plus the
      // conversion error of the reader.
      const double ulp = std::pow(10.0, -static_cast<double>(n.decimals));
      const double tol = 0.5 * ulp + 1e-9;
      return std::fabs(*got - static_cast<double>(n.f)) <= tol;
    }
    case K::String: {
      std::unique_ptr<char[]> buf(new char[n.s.size() + 1]);
      const Unescaped u = v.unescape(buf.get(), n.s.size() + 1);
      return u.ok && !u.truncated && u.size == n.s.size() &&
             std::memcmp(buf.get(), n.s.data(), n.s.size()) == 0;
    }
    case K::Array: {
      if (!v.is_array() || v.size() != n.kids.size()) return false;
      size_t k = 0;
      for (Value e : v.elements()) {
        if (k >= n.kids.size() || !same(n.kids[k], e)) return false;
        ++k;
      }
      return k == n.kids.size();
    }
    case K::Object: {
      if (!v.is_object() || v.size() != n.kids.size()) return false;
      size_t k = 0;
      for (Member m : v.members()) {
        if (k >= n.kids.size() || !m.key.equals(n.keys[k]) ||
            !same(n.kids[k], m.value) ||
            !same(n.kids[k], v.get(n.keys[k]))) {
          return false;
        }
        ++k;
      }
      return k == n.kids.size();
    }
  }
  return false;
}

}  // namespace

void test_writer_to_reader_round_trip() {
  Rng rng(0xC0FFEE);
  size_t objects = 0, arrays = 0;
  for (int iter = 0; iter < 3000; ++iter) {
    const Node root = random_node(rng, 0);
    if (root.kind == K::Object) ++objects;
    if (root.kind == K::Array) ++arrays;
    std::vector<char> buf(8192);
    Writer w(buf.data(), buf.size());
    emit(w, root);
    if (!w.complete()) {
      char m[64];
      std::snprintf(m, sizeof m, "iteration %d: writer failed (%d)", iter,
                    static_cast<int>(w.error()));
      TEST_FAIL_MESSAGE(m);
    }
    Exact in(w.view());
    BasicDocument<256> doc;
    ParseLimits lim;
    lim.max_tokens = 256;
    lim.max_depth = 8;
    lim.max_input = 8192;
    const ParseResult r = doc.parse(in.view(), lim);
    if (!r.ok()) {
      char m[96];
      std::snprintf(m, sizeof m, "iteration %d: %s at %zu", iter,
                    error_name(r.error), r.offset);
      CASE_FAIL(iter, w.view(), m);
    }
    if (doc.token_count() != count_tokens(root)) {
      CASE_FAIL(iter, w.view(), "token count");
    }
    if (!same(root, doc.root())) CASE_FAIL(iter, w.view(), "content differs");

    // Same structure written again gives the same bytes.
    std::vector<char> again(8192);
    Writer w2(again.data(), again.size());
    emit(w2, root);
    if (w2.view() != w.view()) CASE_FAIL(iter, w.view(), "not deterministic");
  }
  TEST_ASSERT_TRUE(objects > 100);
  TEST_ASSERT_TRUE(arrays > 100);
}

void test_writer_output_with_invalid_utf8_still_parses() {
  Rng rng(0xBADBAD);
  for (int iter = 0; iter < 2000; ++iter) {
    std::string raw;
    const size_t n = rng.below(24);
    for (size_t k = 0; k < n; ++k) raw += static_cast<char>(rng.below(256));
    char buf[512];
    Writer w(buf);
    w.begin_object().key(raw).value(raw).end_object();
    TEST_ASSERT_TRUE(w.complete());
    Exact in(w.view());
    Document d;
    const ParseResult r = d.parse(in.view());
    if (!r.ok()) CASE_FAIL(iter, raw, "writer output rejected");
    TEST_ASSERT_EQUAL_UINT(1, d.root().size());
  }
}

// ---- independent reference recogniser -----------------------------------

namespace {

// A second, recursive implementation of the same grammar. Only accept or
// reject is compared; it shares no code with the library.
class Reference {
 public:
  Reference(const std::string& s, int max_depth)
      : s_(s), max_depth_(max_depth) {}

  bool run() {
    if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
        static_cast<unsigned char>(s_[1]) == 0xBB &&
        static_cast<unsigned char>(s_[2]) == 0xBF) {
      return false;
    }
    ws();
    if (!value(0)) return false;
    ws();
    return i_ == s_.size();
  }

 private:
  int peek() const {
    return i_ < s_.size() ? static_cast<unsigned char>(s_[i_]) : -1;
  }
  void ws() {
    while (peek() == ' ' || peek() == '\t' || peek() == '\n' ||
           peek() == '\r') {
      ++i_;
    }
  }
  bool lit(const char* w) {
    const size_t n = std::strlen(w);
    if (s_.compare(i_, n, w) != 0) return false;
    i_ += n;
    return true;
  }
  static bool digit(int c) { return c >= '0' && c <= '9'; }

  bool number() {
    if (peek() == '-') ++i_;
    if (peek() == '0') {
      ++i_;
    } else if (peek() >= '1' && peek() <= '9') {
      while (digit(peek())) ++i_;
    } else {
      return false;
    }
    if (peek() == '.') {
      ++i_;
      if (!digit(peek())) return false;
      while (digit(peek())) ++i_;
    }
    if (peek() == 'e' || peek() == 'E') {
      ++i_;
      if (peek() == '+' || peek() == '-') ++i_;
      if (!digit(peek())) return false;
      while (digit(peek())) ++i_;
    }
    return true;
  }

  bool hex4(uint32_t& cp) {
    cp = 0;
    for (int k = 0; k < 4; ++k) {
      const int c = peek();
      int d;
      if (c >= '0' && c <= '9') d = c - '0';
      else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
      else return false;
      cp = cp * 16 + static_cast<uint32_t>(d);
      ++i_;
    }
    return true;
  }

  static void put_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }

  bool string(std::string& out) {
    if (peek() != '"') return false;
    ++i_;
    for (;;) {
      const int c = peek();
      if (c < 0 || c < 0x20) return false;
      if (c == '"') {
        ++i_;
        return true;
      }
      if (c == '\\') {
        ++i_;
        const int e = peek();
        ++i_;
        switch (e) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u': {
            uint32_t cp;
            if (!hex4(cp)) return false;
            if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (!lit("\\u")) return false;
              uint32_t lo;
              if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            put_utf8(out, cp);
            break;
          }
          default: return false;
        }
        continue;
      }
      if (c < 0x80) {
        out += static_cast<char>(c);
        ++i_;
        continue;
      }
      // Multi-byte: compute the code point and check it is minimal.
      int extra;
      uint32_t cp;
      uint32_t min;
      if (c >= 0xC0 && c <= 0xDF) { extra = 1; cp = c & 0x1F; min = 0x80; }
      else if (c >= 0xE0 && c <= 0xEF) {
        extra = 2; cp = c & 0x0F; min = 0x800;
      } else if (c >= 0xF0 && c <= 0xF7) {
        extra = 3; cp = c & 0x07; min = 0x10000;
      }
      else return false;
      if (i_ + static_cast<size_t>(extra) >= s_.size()) return false;
      for (int k = 1; k <= extra; ++k) {
        const size_t at = i_ + static_cast<size_t>(k);
        const unsigned char cc = static_cast<unsigned char>(s_[at]);
        if ((cc & 0xC0) != 0x80) return false;
        cp = (cp << 6) | (cc & 0x3F);
      }
      if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return false;
      }
      out += s_.substr(i_, static_cast<size_t>(extra) + 1);
      i_ += static_cast<size_t>(extra) + 1;
    }
  }

  bool value(int depth) {
    switch (peek()) {
      case '{': {
        if (depth >= max_depth_) return false;
        ++i_;
        ws();
        std::set<std::string> seen;
        if (peek() == '}') {
          ++i_;
          return true;
        }
        for (;;) {
          std::string key;
          if (!string(key)) return false;
          if (!seen.insert(key).second) return false;
          ws();
          if (peek() != ':') return false;
          ++i_;
          ws();
          if (!value(depth + 1)) return false;
          ws();
          if (peek() == ',') {
            ++i_;
            ws();
            continue;
          }
          if (peek() == '}') {
            ++i_;
            return true;
          }
          return false;
        }
      }
      case '[': {
        if (depth >= max_depth_) return false;
        ++i_;
        ws();
        if (peek() == ']') {
          ++i_;
          return true;
        }
        for (;;) {
          if (!value(depth + 1)) return false;
          ws();
          if (peek() == ',') {
            ++i_;
            ws();
            continue;
          }
          if (peek() == ']') {
            ++i_;
            return true;
          }
          return false;
        }
      }
      case '"': {
        std::string unused;
        return string(unused);
      }
      case 't': return lit("true");
      case 'f': return lit("false");
      case 'n': return lit("null");
      default: return number();
    }
  }

  const std::string& s_;
  int max_depth_;
  size_t i_ = 0;
};

// Visits every value; any out-of-bounds read trips ASan.
size_t exercise(const Value& v) {
  size_t n = 1;
  char out[6];
  (void)v.as_int64();
  (void)v.as_double();
  (void)v.as_float();
  (void)v.as_bool();
  (void)v.as_number_text();
  (void)v.equals("a");
  (void)v.unescape(out, sizeof out);
  (void)v.get("a");
  (void)v.at(1);
  for (Value e : v.elements()) n += exercise(e);
  for (Member m : v.members()) {
    (void)m.key.unescape(out, sizeof out);
    (void)v.get(*m.key.as_string_view());
    n += exercise(m.value);
  }
  return n;
}

const std::string_view kBases[] = {
    "{\"power\":\"on\",\"mode\":\"cool\",\"setpoint\":22.5,\"fan\":\"auto\"}"sv,
    "{\"link\":true,\"setpoint\":22.0,\"room_temp\":23.5,\"compressor_hz\":30,"
    "\"stale\":false,\"valid\":{\"climate\":true,\"iaq\":null}}"sv,
    "[1,-2.5e3,\"a\\n\\u00e9\\ud83d\\ude00\",[true,false,null],{\"k\":[]}]"sv,
    "{\"a\\u0062\":1,\"q\\\"t\":\"\\\\\\/\\b\\f\",\"e\":{},\"l\":[[],[[]]]}"sv,
    "\"plain \xC3\xA9 \xE6\x97\xA5 \xF0\x9F\x98\x80 string\""sv,
    "{\"debug\":{\"mqtt_log\":true,\"packets\":false},\"reboot\":true}"sv,
    "[0,-0,0.5,1e2,1E-2,12345678901234567890,0.1e-2]"sv,
    "  {\"id\" : 17 , \"ok\" : false , \"error\" : \"range\"}  "sv,
};

std::string mutate(Rng& rng, std::string s) {
  static const char kStructural[] = "{}[],:\"\\ -+.eE0123456789tfnu";
  auto pos = [&](size_t extra) {
    return rng.below(static_cast<uint32_t>(s.size() + extra));
  };
  const uint32_t rounds = 1 + rng.below(3);
  for (uint32_t r = 0; r < rounds; ++r) {
    switch (rng.below(7)) {
      case 0:  // flip one bit
        if (!s.empty()) s[pos(0)] ^= static_cast<char>(1u << rng.below(8));
        break;
      case 1:  // replace by a random byte
        if (!s.empty()) s[pos(0)] = static_cast<char>(rng.below(256));
        break;
      case 2: {  // insert a random byte
        const size_t at = pos(1);
        s.insert(s.begin() + at, static_cast<char>(rng.below(256)));
        break;
      }
      case 3: {  // insert a structural character
        const size_t at = pos(1);
        s.insert(s.begin() + at,
                 kStructural[rng.below(sizeof kStructural - 1)]);
        break;
      }
      case 4:  // delete a byte
        if (!s.empty()) s.erase(pos(0), 1);
        break;
      case 5:  // truncate
        if (!s.empty()) s.resize(pos(0));
        break;
      default:  // duplicate a chunk
        if (!s.empty()) {
          const size_t a = pos(0);
          const size_t len = 1 + rng.below(static_cast<uint32_t>(s.size() - a));
          s.insert(a, s.substr(a, len));
        }
        break;
    }
  }
  return s;
}

struct Outcome {
  Error error;
  size_t offset;
  size_t tokens;
  size_t walked;
};

Outcome run_parse(BasicDocument<512>& doc, std::string_view text) {
  ParseLimits lim;
  lim.max_tokens = 512;
  lim.max_depth = 6;
  const ParseResult r = doc.parse(text, lim);
  Outcome o{r.error, r.offset, doc.token_count(), 0};
  if (r.ok()) o.walked = exercise(doc.root());
  return o;
}

}  // namespace

void test_reference_recogniser_agrees_on_the_corpus_bases() {
  for (std::string_view b : kBases) {
    const std::string s(b);
    TEST_ASSERT_TRUE(Reference(s, 6).run());
    Exact in(b);
    BasicDocument<512> doc;
    TEST_ASSERT_TRUE(run_parse(doc, in.view()).error == Error::None);
  }
}

void test_mutation_fuzz_never_crashes_and_matches_the_reference() {
  Rng rng(0x5EEDF00D);
  BasicDocument<512> doc_a;
  BasicDocument<512> doc_b;
  size_t accepted = 0, rejected = 0;
  for (int iter = 0; iter < 50000; ++iter) {
    const std::string base(kBases[rng.below(sizeof kBases / sizeof kBases[0])]);
    const std::string text = rng.chance(5) ? base : mutate(rng, base);
    Exact in(text);

    const Outcome a = run_parse(doc_a, in.view());
    const Outcome b = run_parse(doc_b, in.view());
    // Deterministic across runs and across Document instances.
    if (a.error != b.error || a.offset != b.offset || a.tokens != b.tokens ||
        a.walked != b.walked) {
      CASE_FAIL(iter, text, "non-deterministic result");
    }
    const bool ok = a.error == Error::None;
    if (ok != Reference(text, 6).run()) {
      CASE_FAIL(iter, text, ok ? "accepted but reference rejects"
                               : "rejected but reference accepts");
    }
    if (ok) {
      ++accepted;
      if (a.tokens == 0 || a.walked == 0) CASE_FAIL(iter, text, "empty tree");
    } else {
      ++rejected;
      if (a.offset > text.size()) CASE_FAIL(iter, text, "offset past input");
      if (a.tokens != 0) CASE_FAIL(iter, text, "tokens left after failure");
    }
  }
  // The mutations must exercise both outcomes.
  TEST_ASSERT_TRUE(accepted > 500);
  TEST_ASSERT_TRUE(rejected > 5000);
}

void test_single_byte_substitutions_match_the_reference() {
  const std::string_view bases[] = {
      "{\"a\":[1,\"x\\u00e9\"],\"b\":{\"c\":null},\"d\":-1.5e2}"sv,
      "[\"\\ud83d\\ude00\",true,{\"k\":\"v\"}]"sv,
  };
  BasicDocument<512> doc;
  for (std::string_view b : bases) {
    for (size_t pos = 0; pos < b.size(); ++pos) {
      for (int v = 0; v < 256; ++v) {
        std::string text(b);
        text[pos] = static_cast<char>(v);
        Exact in(text);
        const Outcome o = run_parse(doc, in.view());
        const bool ok = o.error == Error::None;
        if (ok != Reference(text, 6).run()) {
          CASE_FAIL(static_cast<int>(pos), text, "disagrees with reference");
        }
      }
    }
  }
}

void test_reader_never_reads_past_exact_size_input() {
  // Every prefix of every base, in an exact-size heap buffer under ASan.
  BasicDocument<512> doc;
  for (std::string_view b : kBases) {
    for (size_t n = 0; n <= b.size(); ++n) {
      Exact in(b.substr(0, n));
      (void)run_parse(doc, in.view());
    }
  }
}

void test_random_bytes_are_rejected_without_incident() {
  Rng rng(0xABCDEF);
  BasicDocument<512> doc;
  for (int iter = 0; iter < 5000; ++iter) {
    std::string text;
    const size_t n = rng.below(80);
    for (size_t k = 0; k < n; ++k) text += static_cast<char>(rng.below(256));
    Exact in(text);
    const Outcome o = run_parse(doc, in.view());
    if ((o.error == Error::None) != Reference(text, 6).run()) {
      CASE_FAIL(iter, text, "disagrees with reference");
    }
  }
}

void run_property_tests() {
  RUN_TEST(test_writer_to_reader_round_trip);
  RUN_TEST(test_writer_output_with_invalid_utf8_still_parses);
  RUN_TEST(test_reference_recogniser_agrees_on_the_corpus_bases);
  RUN_TEST(test_mutation_fuzz_never_crashes_and_matches_the_reference);
  RUN_TEST(test_single_byte_substitutions_match_the_reference);
  RUN_TEST(test_reader_never_reads_past_exact_size_input);
  RUN_TEST(test_random_bytes_are_rejected_without_incident);
}
