#include "number.hpp"

#include <cmath>
#include <cstring>

namespace e4m::json::detail {

namespace {

// ---- formatting ---------------------------------------------------------

constexpr size_t kMaxIntDigits = 48;

// Most significant digit first. Returns the count (>= 1).
size_t digits_of(uint64_t v, uint8_t* out) {
  uint8_t tmp[20];
  size_t n = 0;
  do {
    tmp[n++] = static_cast<uint8_t>(v % 10);
    v /= 10;
  } while (v != 0);
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
  return n;
}

// m * 2^e as decimal digits, most significant first.
size_t big_digits(uint32_t m, int e, uint8_t* out) {
  uint8_t le[kMaxIntDigits] = {};
  size_t len = 0;
  while (m != 0) {
    le[len++] = static_cast<uint8_t>(m % 10);
    m /= 10;
  }
  for (int k = 0; k < e; ++k) {
    unsigned carry = 0;
    for (size_t i = 0; i < len; ++i) {
      const unsigned d = le[i] * 2u + carry;
      le[i] = static_cast<uint8_t>(d % 10);
      carry = d / 10;
    }
    if (carry != 0) le[len++] = static_cast<uint8_t>(carry);
  }
  if (len == 0) {
    out[0] = 0;
    return 1;
  }
  for (size_t i = 0; i < len; ++i) out[i] = le[len - 1 - i];
  return len;
}

}  // namespace

size_t format_u64(uint64_t v, char* out) {
  uint8_t d[20];
  const size_t n = digits_of(v, d);
  for (size_t i = 0; i < n; ++i) out[i] = static_cast<char>('0' + d[i]);
  return n;
}

size_t format_fixed(float v, unsigned decimals, char* out) {
  if (decimals > 9) decimals = 9;
  uint32_t bits;
  std::memcpy(&bits, &v, sizeof bits);
  const bool neg = (bits >> 31) != 0;
  const uint32_t ex = (bits >> 23) & 0xFF;
  const uint32_t frac = bits & 0x7FFFFF;
  const uint32_t m = ex == 0 ? frac : (frac | 0x800000u);
  const int e = ex == 0 ? -149 : static_cast<int>(ex) - 150;

  uint8_t ip[kMaxIntDigits];
  size_t ilen;
  uint8_t fp[9] = {};
  bool round_up = false;

  if (e >= 0) {
    ilen = big_digits(m, e, ip);
  } else {
    const int k = -e;
    if (k >= 64) {
      // Below 2^-40, which rounds to zero at 9 decimals.
      ip[0] = 0;
      ilen = 1;
    } else {
      const uint64_t mask = (uint64_t{1} << k) - 1;
      uint64_t f = static_cast<uint64_t>(m) & mask;
      ilen = digits_of(static_cast<uint64_t>(m) >> k, ip);
      // f < 2^24 * 10^9 < 2^54, so f * 10 never overflows.
      for (unsigned d = 0; d < decimals; ++d) {
        f *= 10;
        fp[d] = static_cast<uint8_t>(f >> k);
        f &= mask;
      }
      round_up = (f << 1) >= (uint64_t{1} << k);
    }
  }

  if (round_up) {
    int d = static_cast<int>(decimals) - 1;
    bool carry = true;
    for (; carry && d >= 0; --d) {
      if (fp[d] == 9) {
        fp[d] = 0;
      } else {
        ++fp[d];
        carry = false;
      }
    }
    for (int i = static_cast<int>(ilen) - 1; carry && i >= 0; --i) {
      if (ip[i] == 9) {
        ip[i] = 0;
      } else {
        ++ip[i];
        carry = false;
      }
    }
    if (carry) {
      for (size_t i = ilen; i > 0; --i) ip[i] = ip[i - 1];
      ip[0] = 1;
      ++ilen;
    }
  }

  size_t shown = decimals;
  while (shown > 1 && fp[shown - 1] == 0) --shown;
  if (shown == 0) shown = 1;

  bool nonzero = false;
  for (size_t i = 0; i < ilen; ++i) nonzero |= ip[i] != 0;
  for (size_t i = 0; i < decimals; ++i) nonzero |= fp[i] != 0;

  size_t n = 0;
  if (neg && nonzero) out[n++] = '-';
  for (size_t i = 0; i < ilen; ++i) out[n++] = static_cast<char>('0' + ip[i]);
  out[n++] = '.';
  for (size_t i = 0; i < shown; ++i) {
    out[n++] = static_cast<char>('0' + (i < decimals ? fp[i] : 0));
  }
  return n;
}

// ---- parsing ------------------------------------------------------------

namespace {

constexpr int32_t kExpCap = 100000;

struct Parts {
  bool neg = false;
  std::string_view ip;  // integer digits
  std::string_view fp;  // fraction digits
  int32_t exp = 0;      // saturated at +-kExpCap
};

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Strict JSON number grammar over the whole of t.
bool split(std::string_view t, Parts& p) {
  size_t i = 0;
  const size_t n = t.size();
  if (i < n && t[i] == '-') {
    p.neg = true;
    ++i;
  }
  size_t b = i;
  if (i < n && t[i] == '0') {
    ++i;
  } else if (i < n && t[i] >= '1' && t[i] <= '9') {
    while (i < n && is_digit(t[i])) ++i;
  } else {
    return false;
  }
  p.ip = t.substr(b, i - b);
  if (i < n && t[i] == '.') {
    ++i;
    b = i;
    while (i < n && is_digit(t[i])) ++i;
    if (i == b) return false;
    p.fp = t.substr(b, i - b);
  }
  if (i < n && (t[i] == 'e' || t[i] == 'E')) {
    ++i;
    bool eneg = false;
    if (i < n && (t[i] == '+' || t[i] == '-')) {
      eneg = t[i] == '-';
      ++i;
    }
    b = i;
    int32_t x = 0;
    while (i < n && is_digit(t[i])) {
      if (x < kExpCap) x = x * 10 + (t[i] - '0');
      ++i;
    }
    if (i == b) return false;
    if (x > kExpCap) x = kExpCap;
    p.exp = eneg ? -x : x;
  }
  return i == n;
}

// Digit i of ip followed by fp.
char digit_at(const Parts& p, size_t i) {
  return i < p.ip.size() ? p.ip[i] : p.fp[i - p.ip.size()];
}

constexpr uint64_t kExactLimit = uint64_t{1} << 53;

constexpr double kPow10[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                             1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                             1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

}  // namespace

std::optional<int64_t> number_to_int64(std::string_view text) {
  Parts p;
  if (!split(text, p)) return std::nullopt;
  const size_t total = p.ip.size() + p.fp.size();
  size_t first = 0;
  while (first < total && digit_at(p, first) == '0') ++first;
  if (first == total) return int64_t{0};
  size_t last = total;
  while (digit_at(p, last - 1) == '0') --last;

  // value = digits[first, last) * 10^e10
  const int64_t e10 = static_cast<int64_t>(p.exp) -
                      static_cast<int64_t>(p.fp.size()) +
                      static_cast<int64_t>(total - last);
  if (e10 < 0) return std::nullopt;
  const size_t n = last - first;
  if (static_cast<int64_t>(n) + e10 > 19) return std::nullopt;

  uint64_t mag = 0;
  for (size_t i = first; i < last; ++i) {
    mag = mag * 10 + static_cast<uint64_t>(digit_at(p, i) - '0');
  }
  for (int64_t k = 0; k < e10; ++k) mag *= 10;

  constexpr uint64_t kMax = static_cast<uint64_t>(INT64_MAX);
  if (!p.neg) {
    if (mag > kMax) return std::nullopt;
    return static_cast<int64_t>(mag);
  }
  if (mag > kMax + 1) return std::nullopt;
  return static_cast<int64_t>(~mag + 1);
}

std::optional<double> number_to_double(std::string_view text) {
  Parts p;
  if (!split(text, p)) return std::nullopt;
  const size_t total = p.ip.size() + p.fp.size();
  size_t first = 0;
  while (first < total && digit_at(p, first) == '0') ++first;
  if (first == total) return p.neg ? -0.0 : 0.0;
  size_t end = total;  // trailing zeros only shift the exponent
  while (digit_at(p, end - 1) == '0') --end;

  // Keep 19 significant digits; the rest only shift the exponent.
  uint64_t m = 0;
  size_t used = 0;
  size_t i = first;
  for (; i < end && used < 19; ++i, ++used) {
    m = m * 10 + static_cast<uint64_t>(digit_at(p, i) - '0');
  }
  int64_t e10 = static_cast<int64_t>(p.exp) -
                static_cast<int64_t>(p.fp.size()) +
                static_cast<int64_t>(total - i);

  // Decimal magnitude of the value, roughly log10.
  const int64_t mag = e10 + static_cast<int64_t>(used);
  if (mag > 310) return std::nullopt;
  if (mag < -330) return p.neg ? -0.0 : 0.0;

  // Trailing zeros were stripped above; fold them back while m stays exact.
  while (e10 > 22 && m <= kExactLimit / 10) {
    m *= 10;
    --e10;
  }
  double v = static_cast<double>(m);
  if (e10 > 0) {
    for (; e10 > 22; e10 -= 22) v *= 1e22;
    v *= kPow10[e10];
  } else if (e10 < 0) {
    int64_t ne = -e10;
    for (; ne > 22; ne -= 22) v /= 1e22;
    v /= kPow10[ne];
  }
  if (std::isinf(v)) return std::nullopt;
  return p.neg ? -v : v;
}

}  // namespace e4m::json::detail
