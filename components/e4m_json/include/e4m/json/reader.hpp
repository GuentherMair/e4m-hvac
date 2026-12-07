#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

namespace e4m::json {

enum class Type : uint8_t {
  Missing,
  Null,
  Bool,
  Number,
  String,
  Array,
  Object
};

enum class Error : uint8_t {
  None,
  Empty,          // no input, or only whitespace
  Bom,            // UTF-8 byte order mark
  TooLarge,       // input longer than ParseLimits::max_input
  Syntax,         // unexpected character, comment, trailing comma, quote, ...
  UnexpectedEnd,  // input ends inside a value
  TrailingData,   // text after the root value
  BadNumber,      // violates the JSON number grammar (01, 1., .5, -, 1e)
  BadString,      // raw control character inside a string
  BadEscape,      // unknown escape or bad \u digits
  BadSurrogate,   // lone, reversed or unpaired UTF-16 surrogate in \u
  BadUtf8,        // malformed UTF-8 in a string
  DuplicateKey,   // same key twice in one object (after unescaping)
  TooDeep,        // container nesting beyond ParseLimits::max_depth
  TooManyTokens,  // more values and keys than ParseLimits::max_tokens
};

const char* error_name(Error e);

struct ParseLimits {
  uint16_t max_tokens = 96;  // every value and every object key is a token
  uint8_t max_depth = 6;     // nested containers; a scalar root has depth 0
  uint16_t max_input = 4096;
};
// max_tokens is clamped to the pool of the Document, max_depth to this.
constexpr uint8_t kMaxDepthLimit = 32;

struct ParseResult {
  Error error = Error::None;
  size_t offset = 0;  // byte offset of the problem; 0 on success
  bool ok() const { return error == Error::None; }
  explicit operator bool() const { return ok(); }
};

// Decoded string. size excludes the NUL and may include embedded NULs
// (from \u0000). ok is false for a non-string or malformed text.
struct Unescaped {
  size_t size = 0;
  bool ok = false;
  bool truncated = false;  // decoded text did not fit; output is a valid prefix
};

// Decodes the escapes of one string's content (without quotes) into out and
// always NUL-terminates when cap > 0. Never splits a UTF-8 sequence.
Unescaped unescape(std::string_view raw, char* out, size_t cap);

namespace detail {

struct Token {
  Type type = Type::Missing;
  uint16_t start = 0;  // offset of the text; for strings, past the quote
  uint16_t len = 0;
  uint16_t next = 0;   // index after this token's subtree
  uint16_t count = 0;  // elements of an array, pairs of an object
};

struct Tree {
  const Token* tokens = nullptr;
  size_t count = 0;
  std::string_view text;
};

ParseResult parse(std::string_view text, const ParseLimits& limits,
                  Token* pool, size_t pool_size, Tree& out);

}  // namespace detail

class Value;

struct Member;

// Elements of an array or members of an object, in document order.
template <bool Pairs>
class Range;

// Read-only handle into a Document. Cheap to copy. Valid only while the
// Document it came from is alive and has not been re-parsed. Every accessor
// returns nullopt or a Missing handle when the type does not match.
class Value {
 public:
  Value() = default;

  Type type() const;
  bool valid() const { return type() != Type::Missing; }
  explicit operator bool() const { return valid(); }
  bool is_null() const { return type() == Type::Null; }
  bool is_bool() const { return type() == Type::Bool; }
  bool is_number() const { return type() == Type::Number; }
  bool is_string() const { return type() == Type::String; }
  bool is_array() const { return type() == Type::Array; }
  bool is_object() const { return type() == Type::Object; }

  // Elements of an array, pairs of an object, 0 otherwise.
  size_t size() const;
  // Member of an object by decoded key; Missing otherwise. O(n).
  Value get(std::string_view key) const;
  // Element of an array; Missing when out of range or not an array. O(n).
  Value at(size_t index) const;
  Range<false> elements() const;
  Range<true> members() const;

  // Raw text between the quotes, escapes not decoded.
  std::optional<std::string_view> as_string_view() const;
  // Integers only: "22", "22.0" and "2.2e1" give 22; "22.5" and anything
  // outside int64 give nullopt. "-0" gives 0.
  std::optional<int64_t> as_int64() const;
  // Own decimal-to-binary conversion, no strtod and no locale. Correctly
  // rounded for up to 15 significant digits and a decimal exponent within
  // +-22; otherwise within a few ulps. Out-of-range values (1e999) give
  // nullopt, never infinity; underflow gives 0.
  std::optional<double> as_double() const;
  std::optional<float> as_float() const;
  std::optional<bool> as_bool() const;
  // The number exactly as written.
  std::optional<std::string_view> as_number_text() const;

  // True for a string whose decoded text equals s.
  bool equals(std::string_view s) const;
  // Same, ignoring ASCII case: for the case-insensitive input tokens.
  bool iequals(std::string_view s) const;
  // Decodes a string into out; ok is false when this is not a string.
  Unescaped unescape(char* out, size_t cap) const;

 private:
  template <size_t N>
  friend class BasicDocument;
  template <bool P>
  friend class Range;
  Value(const detail::Tree* t, size_t i) : t_(t), i_(i) {}
  const detail::Token* tok() const;

  const detail::Tree* t_ = nullptr;
  size_t i_ = 0;
};

struct Member {
  Value key;  // a string; use key.equals(), key.unescape()
  Value value;
};

template <bool Pairs>
class Range {
 public:
  using Item = std::conditional_t<Pairs, Member, Value>;

  class Iterator {
   public:
    Item operator*() const;
    Iterator& operator++();
    bool operator==(const Iterator& o) const {
      return left_ == o.left_ && (left_ == 0 || idx_ == o.idx_);
    }
    bool operator!=(const Iterator& o) const { return !(*this == o); }

   private:
    friend class Range;
    const detail::Tree* t_ = nullptr;
    size_t idx_ = 0;
    size_t left_ = 0;
  };

  Iterator begin() const { return begin_; }
  Iterator end() const { return Iterator(); }
  size_t size() const { return begin_.left_; }

 private:
  friend class Value;
  Range(const detail::Tree* t, size_t idx, size_t left) {
    begin_.t_ = t;
    begin_.idx_ = idx;
    begin_.left_ = left;
  }
  Iterator begin_;
};

template <bool Pairs>
typename Range<Pairs>::Item Range<Pairs>::Iterator::operator*() const {
  if constexpr (Pairs) {
    return Member{Value(t_, idx_), Value(t_, idx_ + 1)};
  } else {
    return Value(t_, idx_);
  }
}

template <bool Pairs>
typename Range<Pairs>::Iterator& Range<Pairs>::Iterator::operator++() {
  if (left_ == 0) return *this;
  const size_t last = Pairs ? idx_ + 1 : idx_;
  --left_;
  idx_ = last < t_->count ? t_->tokens[last].next : t_->count;
  if (idx_ >= t_->count) left_ = 0;
  return *this;
}

// Parses into a fixed pool of N tokens; no allocation and no copy of the
// input: the text must outlive the Document and everything read from it.
// Strict RFC 8259 subset, see Error for what is rejected.
template <size_t N>
class BasicDocument {
  static_assert(N >= 1 && N <= 4096, "token pool size");

 public:
  BasicDocument() = default;
  BasicDocument(const BasicDocument&) = delete;
  BasicDocument& operator=(const BasicDocument&) = delete;

  // Replaces any previous content; on failure root() is Missing.
  ParseResult parse(std::string_view text,
                    const ParseLimits& limits = ParseLimits()) {
    return detail::parse(text, limits, pool_.data(), N, tree_);
  }
  Value root() const {
    return tree_.count == 0 ? Value() : Value(&tree_, 0);
  }
  size_t token_count() const { return tree_.count; }

 private:
  std::array<detail::Token, N> pool_{};
  detail::Tree tree_;
};

using Document = BasicDocument<96>;

}  // namespace e4m::json
