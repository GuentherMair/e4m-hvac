platform: strict bounded JSON reader and writer, pure.

Replaces any third-party JSON library. No heap, no exceptions, no I/O.
Namespace `e4m::json`; headers `e4m/json/writer.hpp`, `e4m/json/reader.hpp`
(or `e4m/json/json.hpp` for both).

## Writer
```cpp
char buf[512];
json::Writer w(buf);
w.begin_object().key("power").value("on").key("setpoint").value(22.0f, 1)
 .key("link").value(true).end_object();
if (auto doc = w.finish()) publish(*doc);   // nullopt on any error
```
- Output is never written past the buffer and is always NUL-terminated.
- The first error is sticky (`Overflow`, `BadState`, `NonFinite`,
  `DepthLimit`); later calls write nothing. Check `ok()` / `finish()`.
- Commas and colons are automatic; a value without a key in an object, a key
  in an array, a second root value or mismatched `end_*` is `BadState`.
- Floats: `value(float, max_decimals)`, fixed notation only, at most 9
  decimals, at least one digit after the point (`22.0`). Rounds half away
  from zero on the exact binary value. NaN and infinity are `NonFinite`:
  omit such fields instead of writing them.
- Strings: `"` `\` and control characters are escaped; malformed UTF-8 bytes
  become U+FFFD, so the output always parses with the reader.
- There is no overload for a bare `float`/`double`: precision is explicit.

## Reader
```cpp
json::Document doc;                     // 96 tokens, no heap
auto r = doc.parse(text);               // text must outlive doc
if (!r) return reject(json::error_name(r.error), r.offset);
auto fan = doc.root().get("fan").as_string_view();   // nullopt for {"fan":2}
```
- `ParseLimits{max_tokens=96, max_depth=6, max_input=4096}`;
  `BasicDocument<N>` for a larger pool. Depth counts nested containers (a scalar root is depth 0).
- Strict RFC 8259 subset: no BOM, comments, single quotes, trailing commas,
  leading zeros, `NaN`/`Infinity`, raw control characters, bad escapes, lone
  or reversed surrogates, malformed UTF-8, duplicate keys (compared after
  unescaping) or trailing data. Each has its own `Error` and byte offset.
- Strings are views into the input; decode with `Value::unescape()` into a
  caller buffer (reports truncation), or compare with `Value::equals()` /
  `Value::iequals()` (ASCII case-insensitive, for the input tokens).
- Every accessor is type-checked: it returns `std::optional` or a `Missing`
  handle on a mismatch, so a wrong type can never become a null pointer.
- Numbers: `as_int64()` takes only exact integers (`22`, `22.0`, `2.2e1`);
  `as_double()` uses an own converter (no `strtod`, no locale): correctly
  rounded up to 15 significant digits and exponent +-22, within a few ulps
  beyond that; `1e999` is `nullopt`, never infinity.
