#include <unity.h>

#include <string>
#include <vector>

#include "api_rig.hpp"
#include "api_suites.hpp"

using namespace apitest;

namespace {

#define EQ_STR(want, got) \
  TEST_ASSERT_EQUAL_STRING(std::string(want).c_str(), std::string(got).c_str())

struct Out {
  bool ok;
  uint16_t status;
  std::string body;
  std::string err;
  std::string field;
};

// Runs one adapter call and captures the reply it produced.
template <class F>
Out call(F f) {
  api::Response resp;
  Out o;
  o.ok = f(resp);
  o.status = resp.status;
  o.body = std::string(resp.body());
  json::Document d;
  if (d.parse(o.body).ok()) {
    char b[64];
    const auto e = d.root().get("error");
    if (e.is_string()) {
      e.unescape(b, sizeof b);
      o.err = b;
    }
    const auto f2 = d.root().get("field");
    if (f2.is_string()) {
      f2.unescape(b, sizeof b);
      o.field = b;
    }
  }
  return o;
}

Out begin(Rig& rig, std::optional<uint64_t> len) {
  return call([&](api::Response& r) { return rig.ota.begin(len, r); });
}
Out feed(Rig& rig, const uint8_t* p, size_t n) {
  return call([&](api::Response& r) { return rig.ota.feed(p, n, r); });
}
Out finish(Rig& rig) {
  return call([&](api::Response& r) {
    rig.ota.finish(r);
    return r.status == 202;
  });
}

// Feeds `img` in chunks; stops at the first refusal.
Out upload(Rig& rig, const std::vector<uint8_t>& img, size_t chunk,
           bool do_finish = true) {
  Out o = begin(rig, img.size());
  if (!o.ok) return o;
  for (size_t at = 0; at < img.size(); at += chunk) {
    const size_t n = chunk < img.size() - at ? chunk : img.size() - at;
    o = feed(rig, img.data() + at, n);
    if (!o.ok) return o;
  }
  return do_finish ? finish(rig) : o;
}

void test_success_streams_in_chunks_and_schedules_the_reboot() {
  Rig rig;
  const auto img = make_image(10000);
  const Out o = upload(rig, img, 1460);
  TEST_ASSERT_TRUE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(202, o.status);
  EQ_STR("{\"ok\":true}", o.body);
  TEST_ASSERT_TRUE(rig.ota_writer.data == img);
  TEST_ASSERT_TRUE(rig.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.abort_calls);
  // Reboot one second after the reply, as an OTA reboot.
  TEST_ASSERT_EQUAL_UINT(1, rig.system.reboot_calls);
  TEST_ASSERT_TRUE(rig.system.last_reason == RebootReason::Ota);
  TEST_ASSERT_EQUAL_UINT64(1'000'000, rig.system.last_delay_us);
  // Progress and completion were published through the state sink.
  TEST_ASSERT_TRUE(rig.ota_sink.count(OtaState::Receiving) >= 1);
  TEST_ASSERT_EQUAL_UINT(1, rig.ota_sink.count(OtaState::Verifying));
  TEST_ASSERT_EQUAL_UINT(1, rig.ota_sink.count(OtaState::Done));
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_sink.count(OtaState::Failed));
  TEST_ASSERT_TRUE(rig.log.contains("firmware accepted"));
}

void test_chunk_boundaries_do_not_matter() {
  for (size_t chunk : {size_t{1}, size_t{7}, size_t{79}, size_t{80}, size_t{111},
                       size_t{112}, size_t{4096}, size_t{100000}}) {
    Rig rig;
    const auto img = make_image(5000);
    const Out o = upload(rig, img, chunk);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(202, o.status, std::to_string(chunk).c_str());
    TEST_ASSERT_TRUE(rig.ota_writer.data == img);
  }
}

void test_body_is_never_buffered_by_the_adapter() {
  // 4 KB writes reach the writer as they come; nothing waits for the end.
  Rig rig;
  const auto img = make_image(64 * 1024);
  begin(rig, img.size());
  size_t at = 0;
  for (; at < 20000; at += 4096) feed(rig, img.data() + at, 4096);
  TEST_ASSERT_TRUE(rig.ota_writer.data.size() >= 16384);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  rig.ota.abort();
}

void test_missing_or_oversize_length_is_413() {
  Rig rig;
  const uint64_t slot = rig.ota_writer.slot_size();
  for (std::optional<uint64_t> len :
       {std::optional<uint64_t>(), std::optional<uint64_t>(0),
        std::optional<uint64_t>(slot + 1), std::optional<uint64_t>(UINT64_MAX)}) {
    const Out o = begin(rig, len);
    TEST_ASSERT_FALSE(o.ok);
    TEST_ASSERT_EQUAL_UINT16(413, o.status);
    EQ_STR("too_large", o.err);
  }
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.begin_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.write_calls);
  TEST_ASSERT_TRUE(rig.ota.ready());
  // The slot size itself is fine.
  TEST_ASSERT_TRUE(begin(rig, slot).ok);
  rig.ota.abort();
}

void test_tiny_upload_is_an_image_error() {
  Rig rig;
  const Out o = begin(rig, 10);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(400, o.status);
  EQ_STR("image", o.err);
  EQ_STR("size", o.field);
}

struct BadImage {
  const char* name;
  size_t offset;
  uint8_t value;
  const char* field;
};

void test_bad_headers_are_refused_before_the_slot_is_touched() {
  const BadImage cases[] = {
      {"magic", 0, 0x00, "magic"},
      {"magic elf", 0, 0x7F, "magic"},
      {"segments zero", 1, 0, "magic"},
      {"chip esp32", 12, 0x00, "chip"},
      {"chip c3", 12, 0x05, "chip"},
      {"descriptor", 32, 0x00, "descriptor"},
      {"project", 80, 'X', "project"},
      {"project short", 87, 'Z', "project"},
  };
  for (const BadImage& c : cases) {
    Rig rig;
    auto img = make_image(4096);
    img[c.offset] = c.value;
    const Out o = upload(rig, img, 1000);
    TEST_ASSERT_FALSE_MESSAGE(o.ok, c.name);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, o.status, c.name);
    EQ_STR("image", o.err);
    EQ_STR(c.field, o.field);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.ota_writer.begin_calls, c.name);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(0, rig.ota_writer.write_calls, c.name);
    TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
    TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
    TEST_ASSERT_TRUE(rig.ota.ready());  // a new attempt is possible
    TEST_ASSERT_EQUAL_UINT(1, rig.ota_sink.count(OtaState::Failed));
  }
}

void test_bad_header_detected_even_one_byte_at_a_time() {
  Rig rig;
  auto img = make_image(4096);
  img[80] = 'X';
  const Out o = upload(rig, img, 1);
  TEST_ASSERT_FALSE(o.ok);
  EQ_STR("project", o.field);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.write_calls);
}

void test_after_a_refusal_more_chunks_get_no_further_work() {
  Rig rig;
  auto img = make_image(4096);
  img[0] = 0;
  TEST_ASSERT_TRUE(begin(rig, img.size()).ok);
  Out o = feed(rig, img.data(), 200);
  TEST_ASSERT_FALSE(o.ok);
  o = feed(rig, img.data() + 200, 200);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(409, o.status);
  EQ_STR("busy", o.err);
  o = finish(rig);
  TEST_ASSERT_EQUAL_UINT16(409, o.status);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.write_calls);
}

void test_write_failure_aborts_and_keeps_the_old_image() {
  Rig rig;
  rig.ota_writer.fail_write_on_call = 3;
  const auto img = make_image(10000);
  const Out o = upload(rig, img, 1000);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(500, o.status);
  EQ_STR("internal", o.err);
  TEST_ASSERT_TRUE(rig.ota_writer.abort_calls >= 1);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.end_calls);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
  TEST_ASSERT_TRUE(rig.ota.ready());
}

void test_begin_failure_is_503() {
  Rig rig;
  rig.ota_writer.fail_begin = true;
  const Out o = upload(rig, make_image(4096), 1000);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(503, o.status);
  EQ_STR("not_ready", o.err);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

void test_verify_failure_is_an_image_error_and_no_reboot() {
  Rig rig;
  rig.ota_writer.fail_end = true;
  const Out o = upload(rig, make_image(4096), 1000);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(400, o.status);
  EQ_STR("image", o.err);
  EQ_STR("verify", o.field);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
  TEST_ASSERT_TRUE(rig.ota.ready());
}

void test_early_finish_is_truncated() {
  Rig rig;
  const auto img = make_image(8000);
  Rig r2;
  begin(r2, img.size());
  feed(r2, img.data(), 4000);
  const Out f = finish(r2);
  TEST_ASSERT_FALSE(f.ok);
  TEST_ASSERT_EQUAL_UINT16(400, f.status);
  TEST_ASSERT_TRUE(r2.ota_writer.abort_calls >= 1);
  TEST_ASSERT_FALSE(r2.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, r2.system.calls());
}

void test_more_bytes_than_declared_is_413() {
  Rig rig;
  const auto img = make_image(4096);
  begin(rig, 2000);
  Out o = feed(rig, img.data(), 1500);
  TEST_ASSERT_TRUE(o.ok);
  o = feed(rig, img.data() + 1500, 600);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(413, o.status);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  TEST_ASSERT_TRUE(rig.ota_writer.abort_calls >= 1);
}

void test_peer_abort_frees_the_slot_for_a_retry() {
  Rig rig;
  const auto img = make_image(8000);
  begin(rig, img.size());
  feed(rig, img.data(), 3000);
  TEST_ASSERT_TRUE(rig.ota.active());
  rig.ota.abort();
  TEST_ASSERT_FALSE(rig.ota.active());
  TEST_ASSERT_TRUE(rig.ota.ready());
  TEST_ASSERT_TRUE(rig.ota_writer.abort_calls >= 1);
  TEST_ASSERT_FALSE(rig.ota_writer.boot_selected);
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
  rig.ota.abort();  // idempotent
  // The retry works.
  TEST_ASSERT_EQUAL_UINT16(202, upload(rig, img, 1500).status);
}

void test_second_upload_while_one_runs_is_refused() {
  Rig rig;
  const auto img = make_image(8000);
  TEST_ASSERT_TRUE(begin(rig, img.size()).ok);
  const Out o = begin(rig, img.size());
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(409, o.status);
  EQ_STR("busy", o.err);
  // The first upload is unharmed.
  TEST_ASSERT_TRUE(rig.ota.active());
  TEST_ASSERT_TRUE(feed(rig, img.data(), 4000).ok);
  TEST_ASSERT_TRUE(feed(rig, img.data() + 4000, 4000).ok);
  TEST_ASSERT_EQUAL_UINT16(202, finish(rig).status);
}

void test_no_second_upload_after_success() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(202, upload(rig, make_image(4096), 1000).status);
  TEST_ASSERT_FALSE(rig.ota.ready());
  const Out o = begin(rig, 4096);
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_EQUAL_UINT16(409, o.status);
  TEST_ASSERT_EQUAL_UINT(1, rig.ota_writer.begin_calls);  // the boot slot is safe
}

void test_calls_out_of_order_are_refused_not_crashed() {
  Rig rig;
  TEST_ASSERT_EQUAL_UINT16(409, feed(rig, reinterpret_cast<const uint8_t*>("x"), 1).status);
  TEST_ASSERT_EQUAL_UINT16(409, finish(rig).status);
  rig.ota.abort();
  begin(rig, 4096);
  const Out o = feed(rig, nullptr, 5);  // a null chunk with a length
  TEST_ASSERT_FALSE(o.ok);
  TEST_ASSERT_TRUE(rig.ota.ready());
  // An empty chunk is a no-op.
  begin(rig, 4096);
  TEST_ASSERT_TRUE(feed(rig, nullptr, 0).ok);
  rig.ota.abort();
}

// --- through the router ----------------------------------------------------

Req ota_req(Rig& rig, const std::string& len, bool session = true) {
  Req r = make(api::Method::Post, "/api/ota", "");
  r.ctype = "application/octet-stream";
  r.clen = len;
  if (session) r.session(rig.new_session());
  return r;
}

void test_route_authorises_before_the_first_byte() {
  Rig rig;
  // No session: refused, and the adapter is untouched.
  Reply a = rig.send(ota_req(rig, "4096", false));
  TEST_ASSERT_EQUAL_UINT16(401, a.status);
  TEST_ASSERT_TRUE(a.out.action == api::Action::Respond);
  // Session but no CSRF header.
  a = rig.send(ota_req(rig, "4096").no_csrf());
  TEST_ASSERT_EQUAL_UINT16(403, a.status);
  EQ_STR("csrf", a.err());
  // The setup window is not an OTA door.
  rig.setup.active = true;
  Req s = ota_req(rig, "4096", false);
  s.ap();
  TEST_ASSERT_EQUAL_UINT16(401, rig.send(s).status);
  TEST_ASSERT_EQUAL_UINT(0, rig.ota_writer.begin_calls);
  TEST_ASSERT_TRUE(rig.ota.ready());
  TEST_ASSERT_EQUAL_UINT(0, rig.system.calls());
}

void test_route_hands_the_stream_to_the_glue() {
  Rig rig;
  Reply a = rig.send(ota_req(rig, "123456"));
  TEST_ASSERT_TRUE(a.out.action == api::Action::OtaUpload);
  TEST_ASSERT_EQUAL_UINT16(0, a.status);
  TEST_ASSERT_TRUE(a.out.content_length.has_value());
  TEST_ASSERT_EQUAL_UINT64(123456, *a.out.content_length);
  // Declared length beyond 4 KB is normal here, and sent as is.
  a = rig.send(ota_req(rig, "99999999999999999999999"));
  TEST_ASSERT_TRUE(a.out.action == api::Action::OtaUpload);
  TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, *a.out.content_length);
  // Missing or malformed lengths reach the adapter as "missing" (413).
  for (const char* bad : {"", "abc", "-5", "1,2", " 7"}) {
    a = rig.send(ota_req(rig, bad));
    TEST_ASSERT_TRUE_MESSAGE(a.out.action == api::Action::OtaUpload, bad);
    TEST_ASSERT_FALSE_MESSAGE(a.out.content_length.has_value(), bad);
    TEST_ASSERT_EQUAL_UINT16(413, begin(rig, a.out.content_length).status);
  }
}

void test_route_requires_the_octet_stream_content_type() {
  Rig rig;
  for (const char* t : {"", "application/json", "text/plain", "image/png",
                        "multipart/form-data; boundary=x"}) {
    Req r = ota_req(rig, "4096");
    r.ctype = t;
    const Reply a = rig.send(r);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(400, a.status, t);
    EQ_STR("format", a.err());
  }
  Req r = ota_req(rig, "4096");
  r.ctype = "Application/Octet-Stream";
  TEST_ASSERT_TRUE(rig.send(r).out.action == api::Action::OtaUpload);
}

void test_route_refuses_while_busy_or_done() {
  Rig rig;
  const auto img = make_image(4096);
  begin(rig, img.size());
  Reply a = rig.send(ota_req(rig, "4096"));
  TEST_ASSERT_EQUAL_UINT16(409, a.status);
  EQ_STR("busy", a.err());
  rig.ota.abort();
  upload(rig, img, 4096);
  a = rig.send(ota_req(rig, "4096"));
  TEST_ASSERT_EQUAL_UINT16(409, a.status);
}

void test_route_without_an_ota_backend_is_503() {
  Rig rig;
  api::Api bare(api::ApiDeps{rig.clock, rig.sessions, rig.guard, rig.crypto,
                             rig.random, rig.settings, rig.setup, rig.wifi,
                             rig.logs, rig.debug, rig.system, rig.state,
                             rig.commands, nullptr, nullptr,
                             api::BuildInfo{"1", "en", kProject}});
  api::Response resp;
  const Req r = ota_req(rig, "4096");
  const api::Outcome o = bare.handle(r.view(), resp);
  TEST_ASSERT_TRUE(o.action == api::Action::Respond);
  TEST_ASSERT_EQUAL_UINT16(503, resp.status);
}

void test_the_4kb_body_cap_does_not_apply_to_the_stream_route() {
  Rig rig;
  Req r = ota_req(rig, "2000000");
  const Reply a = rig.send(r);
  TEST_ASSERT_TRUE(a.out.action == api::Action::OtaUpload);
  TEST_ASSERT_TRUE(a.status != 413);
}

}  // namespace

void run_ota_tests() {
  RUN_TEST(test_success_streams_in_chunks_and_schedules_the_reboot);
  RUN_TEST(test_chunk_boundaries_do_not_matter);
  RUN_TEST(test_body_is_never_buffered_by_the_adapter);
  RUN_TEST(test_missing_or_oversize_length_is_413);
  RUN_TEST(test_tiny_upload_is_an_image_error);
  RUN_TEST(test_bad_headers_are_refused_before_the_slot_is_touched);
  RUN_TEST(test_bad_header_detected_even_one_byte_at_a_time);
  RUN_TEST(test_after_a_refusal_more_chunks_get_no_further_work);
  RUN_TEST(test_write_failure_aborts_and_keeps_the_old_image);
  RUN_TEST(test_begin_failure_is_503);
  RUN_TEST(test_verify_failure_is_an_image_error_and_no_reboot);
  RUN_TEST(test_early_finish_is_truncated);
  RUN_TEST(test_more_bytes_than_declared_is_413);
  RUN_TEST(test_peer_abort_frees_the_slot_for_a_retry);
  RUN_TEST(test_second_upload_while_one_runs_is_refused);
  RUN_TEST(test_no_second_upload_after_success);
  RUN_TEST(test_calls_out_of_order_are_refused_not_crashed);
  RUN_TEST(test_route_authorises_before_the_first_byte);
  RUN_TEST(test_route_hands_the_stream_to_the_glue);
  RUN_TEST(test_route_requires_the_octet_stream_content_type);
  RUN_TEST(test_route_refuses_while_busy_or_done);
  RUN_TEST(test_route_without_an_ota_backend_is_503);
  RUN_TEST(test_the_4kb_body_cap_does_not_apply_to_the_stream_route);
}
