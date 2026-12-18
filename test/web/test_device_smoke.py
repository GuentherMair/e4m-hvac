"""tools/device_smoke.py against tools/mock_server.py and a fake broker (loopback only)."""
import contextlib
import http.client
import io
import json
import os
import pathlib
import sys
import threading
import unittest
from unittest import mock

sys.path[:0] = [str(pathlib.Path(__file__).resolve().parents[2] / d)
                for d in ("e4x-modules/test/web", "tools")]

from webtest_common import build_web  # noqa: E402

import device_smoke  # noqa: E402
import fake_broker  # noqa: E402
import mock_server  # noqa: E402

PW = "correct horse"

BASE = "e4m/hvac-a1b2c3"


def run_smoke(port, *args):
    """(exit code, parsed lines, raw stdout) of one device_smoke run."""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = device_smoke.main(["--url", f"http://127.0.0.1:{port}", "--timeout", "4", *args])
    lines = [ln for ln in out.getvalue().splitlines() if ln.startswith(("ok ", "not ok "))]
    return code, lines, out.getvalue()


def status_of(lines, fragment):
    for ln in lines:
        if fragment in ln:
            return "SKIP" if "# SKIP" in ln else ("ok" if ln.startswith("ok ") else "not ok")
    raise AssertionError(f"no line for {fragment!r} in {lines}")


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import shutil
        import tempfile
        cls.tmp = tempfile.mkdtemp(prefix="e4m-smoke-")
        build_web.write_outputs(build_web.build("en"), cls.tmp)
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)

    def mock(self, **kw):
        kw.setdefault("password", PW)
        opts = mock_server.Options(port=0, quiet=True, cmd_delay=0.05, ping=0.5, lockout_base=1.0,
                                   reboot_time=0.3, reboot_delay=0.1, ota_chunk_delay=0, setup_finish=0.2,
                                   scan_time=0.1, seed=1, web_dir=self.tmp, **kw)
        try:
            httpd, dev = mock_server.make_server(opts)
        except PermissionError:
            self.skipTest("cannot bind a loopback socket")
        threading.Thread(target=lambda: httpd.serve_forever(poll_interval=0.02), daemon=True).start()

        def stop():
            httpd.shutdown()
            dev.stop()
            httpd.server_close()
        self.addCleanup(stop)
        return httpd.server_address[1]

    def broker(self, **kw):
        b = fake_broker.FakeBroker(**kw)
        self.addCleanup(b.close)
        return b


class Contract(unittest.TestCase):
    def test_the_body_limits_are_the_mocks(self):
        self.assertEqual((device_smoke.MAX_BODY, device_smoke.PUBLIC_MAX_BODY),
                         (mock_server.MAX_BODY, mock_server.PUBLIC_MAX_BODY))

    def test_the_expected_headers_are_the_mocks_and_the_firmwares(self):
        self.assertEqual(device_smoke.EXPECTED_CSP, mock_server.CSP)
        self.assertEqual(device_smoke.DOCUMENT_HEADERS, mock_server.DOCUMENT_HEADERS)

    def test_chunked_decoder_survives_any_split(self):
        wire = b"d\r\nretry: 3000\n\n\r\n6\r\nhello!\r\n0\r\n\r\n"
        for step in (1, 2, 3, 5, len(wire)):
            dec, out = device_smoke.ChunkedDecoder(), b""
            for i in range(0, len(wire), step):
                out += dec.feed(wire[i:i + step])
            self.assertEqual(out, b"retry: 3000\n\nhello!", step)
            self.assertTrue(dec.done)

    def test_mqtt_remaining_length_round_trip(self):
        for n, enc in ((0, b"\x00"), (127, b"\x7f"), (128, b"\x80\x01"), (16383, b"\xff\x7f"),
                       (16384, b"\x80\x80\x01"), (2097151, b"\xff\xff\x7f")):
            self.assertEqual(device_smoke._varint(n), enc)

    def test_fake_broker_topic_filters(self):
        m = fake_broker.topic_matches
        self.assertTrue(m("a/+/c", "a/b/c"))
        self.assertTrue(m("a/#", "a/b/c"))
        self.assertTrue(m("homeassistant/climate/+/+/config", "homeassistant/climate/n/x/config"))
        self.assertFalse(m("a/+", "a/b/c"))
        self.assertFalse(m("a/b", "a/b/c"))

    def test_unreachable_device_fails_every_check_and_exits_non_zero(self):
        code, lines, _ = run_smoke(1, "--password", PW, "--only", "hello,headers,401")
        self.assertEqual(code, 1)
        self.assertTrue(lines and all(ln.startswith("not ok") for ln in lines), lines)


class Report(Base):
    def test_tap_output_and_exit_code(self):
        code, lines, out = run_smoke(self.mock(), "--password", PW, "--only", "hello,headers")
        self.assertEqual(code, 0, out)
        self.assertEqual(len(lines), 3)
        self.assertTrue(lines[0].startswith("ok 1 - hello unauthenticated"))
        self.assertIn("1..3", out)
        self.assertIn("# 3 passed, 0 failed, 0 skipped", out)

    def test_json_report(self):
        port = self.mock()
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = device_smoke.main(["--url", f"http://127.0.0.1:{port}", "--json", "--only", "hello,state shape"])
        self.assertEqual(code, 0)
        doc = json.loads(out.getvalue())
        self.assertEqual((doc["passed"], doc["failed"], doc["skipped"]), (1, 0, 1))
        self.assertEqual({c["status"] for c in doc["checks"]}, {"ok", "skip"})
        self.assertIn("no session", json.dumps(doc))  # skips carry a reason
        self.assertIn("ok 1 - hello unauthenticated", err.getvalue())

    def test_skip_filter(self):
        code, lines, _ = run_smoke(self.mock(), "--only", "headers", "--skip", "api headers")
        self.assertEqual(code, 0)
        self.assertEqual(len(lines), 1)


class Failures(Base):
    def test_a_missing_security_header_fails_the_check(self):
        saved = mock_server.DOCUMENT_HEADERS
        mock_server.DOCUMENT_HEADERS = tuple(h for h in saved if h[0] != "X-Frame-Options")
        self.addCleanup(setattr, mock_server, "DOCUMENT_HEADERS", saved)
        code, lines, _ = run_smoke(self.mock(), "--only", "document headers")
        self.assertEqual(code, 1)
        self.assertIn("X-Frame-Options", lines[0])

    def test_a_wrong_password_stops_the_session_checks_cleanly(self):
        code, lines, _ = run_smoke(self.mock(), "--password", "not the password", "--only", "login,state shape,sse: connect")
        self.assertEqual(code, 1)
        self.assertEqual(status_of(lines, "login: wrong password"), "ok")
        self.assertEqual(status_of(lines, "- login #"), "not ok")
        self.assertEqual(status_of(lines, "state shape"), "SKIP")
        self.assertEqual(status_of(lines, "sse: connect"), "SKIP")

    def test_a_command_that_succeeds_without_a_unit_fails_the_check(self):
        port = self.mock()  # link up: skipped unless allowed, then the cmd may succeed
        code, lines, _ = run_smoke(port, "--password", PW, "--only", "sse: connect,command result")
        self.assertEqual(status_of(lines, "command result"), "SKIP")
        code, lines, _ = run_smoke(self.mock(), "--password", PW, "--hvac-write", "--only", "sse: connect,command result")
        self.assertEqual(code, 0, lines)
        self.assertEqual(status_of(lines, "command result"), "ok")

    def test_stalled_connections_are_cut(self):
        code, lines, out = run_smoke(self.mock(), "--only", "stalled,dripped,silent")
        self.assertEqual(code, 0, out)
        self.assertEqual(len(lines), 3)

    def test_stalled_bodies_with_and_without_a_session(self):
        code, lines, out = run_smoke(self.mock(), "--password", PW, "--only", "login,stalled")
        self.assertEqual(status_of(lines, "stalled"), "ok", out)
        self.assertIn("with a session", out)

    def test_refusals_must_not_wait_for_the_body(self):
        code, lines, out = run_smoke(self.mock(), "--only", "before the body")
        self.assertEqual((code, len(lines)), (0, 1), out)

    def test_a_device_that_reads_before_it_authorises_fails(self):
        real = mock_server.Handler.authorize

        def read_first(handler, auth):
            n = int(handler.headers.get("Content-Length") or 0)
            if 0 < n <= 4096:
                handler.read_exact(n, 3.0)
            real(handler, auth)
        with mock.patch.object(mock_server.Handler, "authorize", read_first):
            code, lines, _ = run_smoke(self.mock(), "--only", "before the body")
        self.assertEqual(status_of(lines, "before the body"), "not ok")

    def test_a_three_second_anonymous_stall_fails(self):
        with mock.patch.object(mock_server, "PUBLIC_BODY_BUDGET", 3.0):
            code, lines, _ = run_smoke(self.mock(), "--only", "stalled")
        self.assertEqual(status_of(lines, "stalled"), "not ok")

    def test_a_large_login_body_limit_fails(self):
        with mock.patch.object(mock_server, "PUBLIC_MAX_BODY", 4096):
            code, lines, _ = run_smoke(self.mock(), "--only", "body limit")
        self.assertEqual(status_of(lines, "body limit"), "not ok")


class Mqtt(Base):
    def run_mqtt(self, broker, *extra):
        port = self.mock()
        return run_smoke(port, "--password", PW, "--broker", f"127.0.0.1:{broker.port}", "--mqtt-timeout", "1.5",
                         "--only", "mqtt", *extra)

    def test_a_healthy_device_passes(self):
        code, lines, out = self.run_mqtt(self.broker())
        self.assertEqual(code, 0, out)
        self.assertEqual(len(lines), 3)
        self.assertTrue(all(ln.startswith("ok") and "SKIP" not in ln for ln in lines), lines)

    def test_offline_availability_fails(self):
        code, lines, _ = self.run_mqtt(self.broker(availability=b"offline"))
        self.assertEqual(code, 1)
        self.assertEqual(status_of(lines, "availability"), "not ok")

    def test_missing_availability_fails(self):
        code, lines, _ = self.run_mqtt(self.broker(availability=None))
        self.assertEqual(status_of(lines, "availability"), "not ok")

    def test_missing_discovery_fails_when_it_is_on(self):
        code, lines, _ = self.run_mqtt(self.broker(discovery=False))
        self.assertEqual(status_of(lines, "mqtt: discovery"), "not ok")

    def test_wrong_firmware_in_sys_state_fails(self):
        code, lines, _ = self.run_mqtt(self.broker(fw="9.9.9"))
        self.assertEqual(status_of(lines, "availability, hvac/state"), "not ok")

    def test_no_command_result_fails(self):
        code, lines, _ = self.run_mqtt(self.broker(answer_commands=False))
        self.assertEqual(status_of(lines, "command results"), "not ok")

    def test_a_refusing_broker_fails(self):
        code, lines, _ = self.run_mqtt(self.broker(refuse=5))
        self.assertEqual(status_of(lines, "availability, hvac/state"), "not ok")

    def test_broker_credentials_from_flags(self):
        broker = self.broker(credentials=("mq-user", "mq-pass"))
        code, lines, out = self.run_mqtt(broker, "--broker-user", "mq-user", "--broker-password", "mq-pass")
        self.assertEqual(code, 0, out)
        self.assertEqual(set(broker.seen_credentials), {("mq-user", "mq-pass")})

    def test_broker_credentials_from_the_environment_keep_secrets_off_the_command_line(self):
        broker = self.broker(credentials=("mq-user", "mq-pass"))
        env = {"E4M_BROKER_USER": "mq-user", "E4M_BROKER_PASSWORD": "mq-pass"}
        with mock.patch.dict(os.environ, env):
            code, lines, out = self.run_mqtt(broker)
        self.assertEqual(code, 0, out)
        self.assertEqual(set(broker.seen_credentials), {("mq-user", "mq-pass")})

    def test_a_flag_wins_over_the_environment(self):
        broker = self.broker(credentials=("mq-user", "mq-pass"))
        env = {"E4M_BROKER_USER": "other", "E4M_BROKER_PASSWORD": "wrong"}
        with mock.patch.dict(os.environ, env):
            code, _, out = self.run_mqtt(broker, "--broker-user", "mq-user", "--broker-password", "mq-pass")
        self.assertEqual(code, 0, out)

    def test_wrong_or_missing_broker_credentials_fail_the_checks(self):
        for env in ({}, {"E4M_BROKER_USER": "mq-user", "E4M_BROKER_PASSWORD": "nope"}):
            with self.subTest(env=sorted(env)), mock.patch.dict(os.environ, env, clear=True):
                code, lines, _ = self.run_mqtt(self.broker(credentials=("mq-user", "mq-pass")))
                self.assertEqual(code, 1)
                self.assertEqual(status_of(lines, "availability, hvac/state"), "not ok")

    def test_admin_password_from_the_environment(self):
        with mock.patch.dict(os.environ, {"E4M_ADMIN_PASSWORD": PW}):
            code, lines, out = run_smoke(self.mock(), "--only", "state shape,login")
        self.assertEqual(code, 0, out)
        self.assertTrue(all("# SKIP" not in ln for ln in lines), lines)

    def test_no_broker_skips(self):
        code, lines, _ = run_smoke(self.mock(), "--password", PW, "--only", "mqtt")
        self.assertEqual(code, 0)
        self.assertEqual([status_of([ln], "mqtt") for ln in lines], ["SKIP"] * 3)


class ApMode(Base):
    def test_button_setup_with_an_admin_password(self):
        code, lines, out = run_smoke(self.mock(setup="button"), "--ap-mode", "--skip", "stalled,dripped")
        self.assertEqual(code, 0, out)
        self.assertEqual(status_of(lines, "setup AP: scan"), "ok")
        self.assertEqual(status_of(lines, "captive"), "ok")
        self.assertEqual(status_of(lines, "validation"), "ok")
        self.assertNotIn("sse:", out)

    def test_first_boot_without_a_password(self):
        code, lines, out = run_smoke(self.mock(setup="first", password=None), "--ap-mode", "--skip", "stalled,dripped")
        self.assertEqual(code, 0, out)
        self.assertEqual(status_of(lines, "login: wrong password"), "SKIP")
        self.assertNotIn("not ok", out)

    def test_ap_mode_against_a_station_device_fails(self):
        code, lines, _ = run_smoke(self.mock(), "--ap-mode", "--only", "hello")
        self.assertEqual(code, 1)

    def test_an_unreadable_admin_record_is_reported_and_setup_stays_closed(self):
        port = self.mock(auth_fault=True, password=None)
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        c.request("GET", "/api/hello")
        hello = json.loads(c.getresponse().read())
        c.close()
        self.assertTrue(hello["auth_fault"])
        self.assertFalse(hello["admin_set"])  # the setup form asks for a new one
        self.assertFalse(hello["setup"])      # ... but only the button opens it
        code, lines, out = run_smoke(port, "--only", "hello,401,setup routes,wrong password")
        self.assertEqual(code, 0, out)
        self.assertEqual(status_of(lines, "login: wrong password"), "SKIP")


class Lockout(Base):
    def test_the_lockout_check_covers_login_and_password_change(self):
        code, lines, out = run_smoke(self.mock(), "--password", PW, "--only", "lockout")
        self.assertEqual(code, 0, out)
        self.assertEqual(status_of(lines, "lockout"), "ok")
        self.assertIn("password change locked too", out)

    def test_a_device_that_never_locks_fails(self):
        with mock.patch.object(mock_server.LoginGuard, "THRESHOLD", 1000):
            code, lines, _ = run_smoke(self.mock(), "--password", PW, "--only", "lockout")
        self.assertEqual(code, 1)
        self.assertEqual(status_of(lines, "lockout"), "not ok")

    def test_an_unguarded_password_change_fails(self):
        port = self.mock()
        auth, body, _ = mock_server.ROUTES["/api/auth/password"]["PUT"]

        def open_route(dev, req):
            raise mock_server.ApiErr(403, "forbidden", "current")
        with mock.patch.dict(mock_server.ROUTES["/api/auth/password"], {"PUT": (auth, body, open_route)}):
            code, lines, _ = run_smoke(port, "--password", PW, "--only", "lockout")
        self.assertEqual(code, 1)
        self.assertEqual(status_of(lines, "lockout"), "not ok")

    def test_a_longer_first_lock_than_the_rules_allow_fails(self):
        port = self.mock()
        with mock.patch.object(mock_server.LoginGuard, "remaining", lambda self, src: 90.0 if self.slots else 0.0):
            code, lines, _ = run_smoke(port, "--password", PW, "--only", "lockout")
        self.assertEqual(status_of(lines, "lockout"), "not ok")

    def test_a_used_up_setup_rate_limit_skips_the_validation_check(self):
        port = self.mock(setup="first", password=None)
        c = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        for _ in range(5):
            c.request("POST", "/api/setup", body=b"{}", headers={"Content-Type": "application/json", "X-E4M": "1"})
            c.getresponse().read()
        c.close()
        code, lines, out = run_smoke(port, "--ap-mode", "--only", "validation")
        self.assertEqual(code, 0, out)
        self.assertEqual(status_of(lines, "validation"), "SKIP")
        self.assertIn("rate limit", out)


class FullRun(Base):
    def test_every_check_passes_against_the_mock(self):
        port = self.mock(link_down=True)
        broker = self.broker()
        code, lines, out = run_smoke(port, "--password", PW, "--broker", f"127.0.0.1:{broker.port}",
                                     "--ping-timeout", "5", "--mqtt-timeout", "2")
        self.assertEqual(code, 0, out)
        self.assertGreaterEqual(len(lines), 20)
        self.assertNotIn("SKIP", out)
        self.assertIn("0 failed, 0 skipped", out)


if __name__ == "__main__":
    unittest.main()
