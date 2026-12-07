#include "e4m/json/reader.hpp"

#include <cstring>

#include "number.hpp"
#include "text.hpp"

namespace e4m::json {

using detail::Dec;
using detail::Decoder;
using detail::Token;
using detail::Tree;

const char* error_name(Error e) {
  switch (e) {
    case Error::None: return "none";
    case Error::Empty: return "empty";
    case Error::Bom: return "bom";
    case Error::TooLarge: return "too_large";
    case Error::Syntax: return "syntax";
    case Error::UnexpectedEnd: return "unexpected_end";
    case Error::TrailingData: return "trailing_data";
    case Error::BadNumber: return "bad_number";
    case Error::BadString: return "bad_string";
    case Error::BadEscape: return "bad_escape";
    case Error::BadSurrogate: return "bad_surrogate";
    case Error::BadUtf8: return "bad_utf8";
    case Error::DuplicateKey: return "duplicate_key";
    case Error::TooDeep: return "too_deep";
    case Error::TooManyTokens: return "too_many_tokens";
  }
  return "unknown";
}

// ---- parser -------------------------------------------------------------

namespace {

class Parser {
 public:
  Parser(std::string_view text, const ParseLimits& lim, Token* pool,
         size_t cap)
      : in_(text),
        s_(reinterpret_cast<const unsigned char*>(text.data())),
        n_(text.size()),
        tok_(pool),
        cap_(lim.max_tokens < cap ? lim.max_tokens : cap),
        max_depth_(lim.max_depth < kMaxDepthLimit ? lim.max_depth
                                                  : kMaxDepthLimit) {}

  // Returns the token count, or 0 with error()/offset() set.
  size_t run();
  Error error() const { return err_; }
  size_t offset() const { return at_; }

 private:
  enum class Phase : uint8_t { Value, Key, After };

  bool fail(Error e, size_t at) {
    err_ = e;
    at_ = at;
    return false;
  }
  size_t die(Error e, size_t at) {
    fail(e, at);
    return 0;
  }
  void skip_ws() {
    while (i_ < n_ && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' ||
                       s_[i_] == '\r')) {
      ++i_;
    }
  }
  bool alloc(Type type, size_t start, size_t len, size_t& idx);
  bool scan_string(size_t& start, size_t& len);
  bool scan_number();
  bool scan_literal(const char* word, Type type);
  void value_done();
  void close_container();
  bool check_duplicate(size_t parent, size_t key_idx);

  std::string_view in_;
  const unsigned char* s_;
  size_t n_;
  Token* tok_;
  size_t cap_;
  size_t max_depth_;
  size_t i_ = 0;
  size_t count_ = 0;
  size_t depth_ = 0;
  uint16_t stack_[kMaxDepthLimit] = {};
  Error err_ = Error::None;
  size_t at_ = 0;
};

bool Parser::alloc(Type type, size_t start, size_t len, size_t& idx) {
  if (count_ >= cap_) return fail(Error::TooManyTokens, start);
  idx = count_++;
  Token& t = tok_[idx];
  t.type = type;
  t.start = static_cast<uint16_t>(start);
  t.len = static_cast<uint16_t>(len);
  t.next = static_cast<uint16_t>(idx + 1);
  t.count = 0;
  return true;
}

bool Parser::scan_string(size_t& start, size_t& len) {
  const size_t base = i_ + 1;
  Decoder d(in_.data() + base, n_ - base, true);
  Dec r;
  while ((r = d.next()) == Dec::Ok) {
  }
  switch (r) {
    case Dec::End:
      start = base;
      len = d.pos();
      i_ = base + d.pos() + 1;
      return true;
    case Dec::Truncated: return fail(Error::UnexpectedEnd, n_);
    case Dec::BadChar: return fail(Error::BadString, base + d.error_pos());
    case Dec::BadEscape: return fail(Error::BadEscape, base + d.error_pos());
    case Dec::BadSurrogate:
      return fail(Error::BadSurrogate, base + d.error_pos());
    default: return fail(Error::BadUtf8, base + d.error_pos());
  }
}

bool Parser::scan_number() {
  auto digit = [&](size_t k) {
    return k < n_ && s_[k] >= '0' && s_[k] <= '9';
  };
  size_t i = i_;
  if (s_[i] == '-') ++i;
  if (i < n_ && s_[i] == '0') {
    ++i;
    if (digit(i)) return fail(Error::BadNumber, i);
  } else if (i < n_ && s_[i] >= '1' && s_[i] <= '9') {
    while (digit(i)) ++i;
  } else {
    return fail(Error::BadNumber, i);
  }
  if (i < n_ && s_[i] == '.') {
    ++i;
    if (!digit(i)) return fail(Error::BadNumber, i);
    while (digit(i)) ++i;
  }
  if (i < n_ && (s_[i] == 'e' || s_[i] == 'E')) {
    ++i;
    if (i < n_ && (s_[i] == '+' || s_[i] == '-')) ++i;
    if (!digit(i)) return fail(Error::BadNumber, i);
    while (digit(i)) ++i;
  }
  size_t idx;
  if (!alloc(Type::Number, i_, i - i_, idx)) return false;
  i_ = i;
  return true;
}

bool Parser::scan_literal(const char* word, Type type) {
  const size_t len = std::strlen(word);
  for (size_t k = 0; k < len; ++k) {
    if (i_ + k >= n_) return fail(Error::UnexpectedEnd, n_);
    if (s_[i_ + k] != static_cast<unsigned char>(word[k])) {
      return fail(Error::Syntax, i_ + k);
    }
  }
  size_t idx;
  if (!alloc(type, i_, len, idx)) return false;
  i_ += len;
  return true;
}

// An array counts its elements as they complete; objects count at the key.
void Parser::value_done() {
  if (depth_ > 0 && tok_[stack_[depth_ - 1]].type == Type::Array) {
    ++tok_[stack_[depth_ - 1]].count;
  }
}

void Parser::close_container() {
  Token& t = tok_[stack_[--depth_]];
  t.next = static_cast<uint16_t>(count_);
  t.len = static_cast<uint16_t>(i_ - t.start);
  value_done();
}

bool Parser::check_duplicate(size_t parent, size_t key_idx) {
  const Token& k = tok_[key_idx];
  const std::string_view raw(in_.data() + k.start, k.len);
  for (size_t j = parent + 1; j < key_idx; j = tok_[j + 1].next) {
    const Token& o = tok_[j];
    if (detail::same_text(std::string_view(in_.data() + o.start, o.len), raw)) {
      return fail(Error::DuplicateKey, k.start);
    }
  }
  return true;
}

size_t Parser::run() {
  if (n_ >= 3 && s_[0] == 0xEF && s_[1] == 0xBB && s_[2] == 0xBF) {
    return die(Error::Bom, 0);
  }
  skip_ws();
  if (i_ >= n_) return die(Error::Empty, n_);

  Phase phase = Phase::Value;
  for (;;) {
    skip_ws();
    if (phase == Phase::Value) {
      if (i_ >= n_) return die(Error::UnexpectedEnd, n_);
      const unsigned char c = s_[i_];
      bool ok = true;
      if (c == '{' || c == '[') {
        if (depth_ >= max_depth_) return die(Error::TooDeep, i_);
        size_t idx;
        if (!alloc(c == '{' ? Type::Object : Type::Array, i_, 0, idx)) {
          return 0;
        }
        stack_[depth_++] = static_cast<uint16_t>(idx);
        ++i_;
        skip_ws();
        if (i_ >= n_) return die(Error::UnexpectedEnd, n_);
        if (c == '{') {
          if (s_[i_] == '}') {
            ++i_;
            close_container();
            phase = Phase::After;
          } else {
            phase = Phase::Key;
          }
        } else if (s_[i_] == ']') {
          ++i_;
          close_container();
          phase = Phase::After;
        }
        continue;
      }
      if (c == '"') {
        size_t start, len, idx;
        ok = scan_string(start, len) && alloc(Type::String, start, len, idx);
      } else if (c == '-' || (c >= '0' && c <= '9')) {
        ok = scan_number();
      } else if (c == 't') {
        ok = scan_literal("true", Type::Bool);
      } else if (c == 'f') {
        ok = scan_literal("false", Type::Bool);
      } else if (c == 'n') {
        ok = scan_literal("null", Type::Null);
      } else {
        ok = fail(Error::Syntax, i_);
      }
      if (!ok) return 0;
      value_done();
      phase = Phase::After;
    } else if (phase == Phase::Key) {
      if (i_ >= n_) return die(Error::UnexpectedEnd, n_);
      if (s_[i_] != '"') return die(Error::Syntax, i_);
      size_t start, len, idx;
      if (!scan_string(start, len)) return 0;
      if (!alloc(Type::String, start, len, idx)) return 0;
      const size_t parent = stack_[depth_ - 1];
      ++tok_[parent].count;
      if (!check_duplicate(parent, idx)) return 0;
      skip_ws();
      if (i_ >= n_) return die(Error::UnexpectedEnd, n_);
      if (s_[i_] != ':') return die(Error::Syntax, i_);
      ++i_;
      phase = Phase::Value;
    } else {
      if (depth_ == 0) {
        if (i_ != n_) return die(Error::TrailingData, i_);
        return count_;
      }
      if (i_ >= n_) return die(Error::UnexpectedEnd, n_);
      const bool object = tok_[stack_[depth_ - 1]].type == Type::Object;
      const unsigned char c = s_[i_];
      if (c == ',') {
        ++i_;
        phase = object ? Phase::Key : Phase::Value;
      } else if (c == (object ? '}' : ']')) {
        ++i_;
        close_container();
      } else {
        return die(Error::Syntax, i_);
      }
    }
  }
}

}  // namespace

namespace detail {

ParseResult parse(std::string_view text, const ParseLimits& limits,
                  Token* pool, size_t pool_size, Tree& out) {
  out = Tree();
  ParseResult res;
  if (text.size() > limits.max_input) {
    res.error = Error::TooLarge;
    res.offset = limits.max_input;
    return res;
  }
  Parser p(text, limits, pool, pool_size);
  const size_t n = p.run();
  if (n == 0) {
    res.error = p.error();
    res.offset = p.offset();
    return res;
  }
  out.tokens = pool;
  out.count = n;
  out.text = text;
  return res;
}

}  // namespace detail

// ---- unescape -----------------------------------------------------------

Unescaped unescape(std::string_view raw, char* out, size_t cap) {
  Unescaped r;
  if (out == nullptr || cap == 0) return r;
  out[0] = '\0';
  Decoder d(raw);
  for (;;) {
    const Dec s = d.next();
    if (s == Dec::End) {
      r.ok = true;
      break;
    }
    if (s != Dec::Ok) break;
    if (r.size + d.size() > cap - 1) {
      r.ok = true;
      r.truncated = true;
      break;
    }
    std::memcpy(out + r.size, d.bytes(), d.size());
    r.size += d.size();
  }
  out[r.size] = '\0';
  return r;
}

// ---- Value --------------------------------------------------------------

const Token* Value::tok() const {
  if (t_ == nullptr || i_ >= t_->count) return nullptr;
  return &t_->tokens[i_];
}

Type Value::type() const {
  const Token* t = tok();
  return t == nullptr ? Type::Missing : t->type;
}

size_t Value::size() const {
  const Token* t = tok();
  if (t == nullptr || (t->type != Type::Array && t->type != Type::Object)) {
    return 0;
  }
  return t->count;
}

namespace {

std::string_view text_of(const Tree& tree, const Token& t) {
  return std::string_view(tree.text.data() + t.start, t.len);
}

}  // namespace

Value Value::get(std::string_view key) const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Object) return Value();
  size_t j = i_ + 1;
  for (size_t n = t->count; n > 0 && j + 1 < t_->count; --n) {
    const Token& k = t_->tokens[j];
    if (detail::equals_plain(text_of(*t_, k), key)) return Value(t_, j + 1);
    j = t_->tokens[j + 1].next;
  }
  return Value();
}

Value Value::at(size_t index) const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Array || index >= t->count) {
    return Value();
  }
  size_t j = i_ + 1;
  for (size_t k = 0; k < index && j < t_->count; ++k) j = t_->tokens[j].next;
  return j < t_->count ? Value(t_, j) : Value();
}

Range<false> Value::elements() const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Array || t->count == 0) {
    return Range<false>(t_, 0, 0);
  }
  return Range<false>(t_, i_ + 1, t->count);
}

Range<true> Value::members() const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Object || t->count == 0) {
    return Range<true>(t_, 0, 0);
  }
  return Range<true>(t_, i_ + 1, t->count);
}

std::optional<std::string_view> Value::as_string_view() const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::String) return std::nullopt;
  return text_of(*t_, *t);
}

std::optional<std::string_view> Value::as_number_text() const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Number) return std::nullopt;
  return text_of(*t_, *t);
}

std::optional<int64_t> Value::as_int64() const {
  const auto text = as_number_text();
  if (!text) return std::nullopt;
  return detail::number_to_int64(*text);
}

std::optional<double> Value::as_double() const {
  const auto text = as_number_text();
  if (!text) return std::nullopt;
  return detail::number_to_double(*text);
}

std::optional<float> Value::as_float() const {
  const auto d = as_double();
  if (!d) return std::nullopt;
  // Casting an out-of-range double to float is undefined: check first.
  if (*d > 3.4028234663852886e38 || *d < -3.4028234663852886e38) {
    return std::nullopt;
  }
  return static_cast<float>(*d);
}

std::optional<bool> Value::as_bool() const {
  const Token* t = tok();
  if (t == nullptr || t->type != Type::Bool) return std::nullopt;
  return t_->text[t->start] == 't';
}

bool Value::equals(std::string_view s) const {
  const auto raw = as_string_view();
  if (!raw) return false;
  return detail::equals_plain(*raw, s);
}

bool Value::iequals(std::string_view s) const {
  const auto raw = as_string_view();
  if (!raw) return false;
  return detail::iequals_plain(*raw, s);
}

Unescaped Value::unescape(char* out, size_t cap) const {
  const auto raw = as_string_view();
  if (!raw) {
    Unescaped r;
    if (out != nullptr && cap > 0) out[0] = '\0';
    return r;
  }
  return json::unescape(*raw, out, cap);
}

}  // namespace e4m::json
