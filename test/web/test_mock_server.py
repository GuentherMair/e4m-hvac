"""The mock device must follow the REST/SSE and security contract (loopback only)."""
import gzip
import http.client
import json
import queue
import pathlib
import re
import socket
import sys
import threading
import time
import unittest

sys.path[:0] = [str(pathlib.Path(__file__).resolve().parents[2] / d)
                for d in ("e4x-modules/test/web", "tools")]

from webtest_common import build_web, tmp_dir  # noqa: E402

import mock_server  # noqa: E402

REPO = pathlib.Path(__file__).resolve().parents[2]
PW = "correct horse"
H = {"Content-Type": "application/json", "X-E4M": "1"}


def start(testcase, web_dir, **kw):
    kw.setdefault("password", PW)
    kw.setdefault("lockout_base", 0.3)
    opts = mock_server.Options(port=0, quiet=True, cmd_delay=0.05, ping=0.2,
                               reboot_time=0.3, reboot_delay=0.1, ota_chunk_delay=0, setup_finish=0.2, scan_time=0.1,
                               seed=1, web_dir=str(web_dir), **kw)
    try:
        httpd, dev = mock_server.make_server(opts)
    except PermissionError:
        testcase.skipTest("cannot bind a loopback socket")
    t = threading.Thread(target=lambda: httpd.serve_forever(poll_interval=0.02), daemon=True)
    t.start()

    def stop():
        httpd.shutdown()
        dev.stop()
        httpd.server_close()
    testcase.addCleanup(stop)
    return httpd.server_address[1], dev


class Client:
    def __init__(self, port):
        self.port = port
        self.cookie = None

    def call(self, method, path, body=None, headers=None, raw=None, auth=True):
        h = dict(headers if headers is not None else H)
        if self.cookie and auth:
            h["Cookie"] = self.cookie
        data = raw if raw is not None else (None if body is None else json.dumps(body).encode())
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            c.request(method, path, body=data, headers=h)
            r = c.getresponse()
            payload = r.read()
            try:
                js = json.loads(payload) if payload and "json" in (r.getheader("Content-Type") or "") else None
            except ValueError:
                js = None
            return r.status, js, r, payload
        finally:
            c.close()

    def login(self, pw=PW):
        s, js, r, _ = self.call("POST", "/api/login", {"password": pw})
        if s == 204:
            self.cookie = r.getheader("Set-Cookie").split(";")[0]
        return s, js, r


class Sse:
    def __init__(self, port, cookie):
        self.q = queue.Queue()
        self.conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        self.conn.request("GET", "/api/events", headers={"Cookie": cookie})
        self.resp = self.conn.getresponse()
        self.closed = threading.Event()
        threading.Thread(target=self.pump, daemon=True).start()

    def pump(self):
        name = None
        try:
            for raw in self.resp:
                line = raw.decode().rstrip("\n")
                if line.startswith("event: "):
                    name = line[7:]
                elif line.startswith("data: ") and name:
                    self.q.put((name, json.loads(line[6:])))
                    name = None
        except (OSError, ValueError, http.client.HTTPException):
            pass
        self.closed.set()

    def wait(self, name, pred=lambda d: True, timeout=3.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                n, d = self.q.get(timeout=max(0.01, end - time.monotonic()))
            except queue.Empty:
                break
            if n == name and pred(d):
                return d
        raise AssertionError(f"no '{name}' event")

    def close(self):
        self.conn.close()


class Base(unittest.TestCase):
    web = None

    @classmethod
    def setUpClass(cls):
        import shutil
        import tempfile
        cls.tmp = tempfile.mkdtemp(prefix="e4m-mock-")
        build_web.write_outputs(build_web.build("en"), cls.tmp)
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)

    def server(self, **kw):
        port, dev = start(self, self.tmp, **kw)
        c = Client(port)
        return c, dev

    def authed(self, **kw):
        c, dev = self.server(**kw)
        self.assertEqual(c.login()[0], 204)
        return c, dev


class Security(Base):
    SESSION_ROUTES = [
        ("GET", "/api/state"), ("GET", "/api/events"), ("POST", "/api/hvac"), ("POST", "/api/hvac/remote_temp"),
        ("GET", "/api/config/net"), ("PUT", "/api/config/net"), ("GET", "/api/config/mqtt"),
        ("PUT", "/api/config/mqtt"), ("GET", "/api/config/unit"), ("PUT", "/api/config/unit"),
        ("GET", "/api/config/env"), ("PUT", "/api/config/env"), ("PUT", "/api/auth/password"),
        ("GET", "/api/log"), ("PUT", "/api/debug"), ("POST", "/api/ota"), ("POST", "/api/reboot"),
        ("POST", "/api/factory-reset"), ("POST", "/api/logout"),
    ]
    SETUP_ROUTES = [("GET", "/api/wifi/scan"), ("POST", "/api/setup")]

    def test_every_session_route_rejects_anonymous_with_401(self):
        c, _ = self.server()
        for m, p in self.SESSION_ROUTES:
            with self.subTest(m=m, p=p):
                s, js, _, _ = c.call(m, p, {} if m != "GET" else None)
                self.assertEqual((s, js), (401, {"error": "auth"}))

    def test_bad_cookie_is_anonymous(self):
        c, _ = self.server()
        for cookie in ["sid=" + "0" * 32, "sid=abc", "sid=", "x=1"]:
            h = dict(H, Cookie=cookie)
            self.assertEqual(c.call("GET", "/api/state", headers=h, auth=False)[0], 401, cookie)

    def test_setup_routes_are_closed_outside_setup(self):
        c, _ = self.server()
        for m, p in self.SETUP_ROUTES:
            with self.subTest(p=p):
                s, js, _, _ = c.call(m, p, {} if m == "POST" else None)
                self.assertEqual((s, js), (403, {"error": "forbidden"}))

    def test_session_does_not_open_setup_routes(self):
        c, _ = self.authed()
        self.assertEqual(c.call("GET", "/api/wifi/scan")[0], 403)

    def test_csrf_header_required_on_every_non_get(self):
        c, _ = self.authed()
        for m, p in self.SESSION_ROUTES:
            if m == "GET" or p == "/api/events":
                continue
            with self.subTest(m=m, p=p):
                s, js, _, _ = c.call(m, p, {}, headers={"Content-Type": "application/json"})
                self.assertEqual((s, js), (403, {"error": "csrf"}))
        s, js, _, _ = c.call("POST", "/api/login", {"password": PW}, headers={"Content-Type": "application/json"},
                             auth=False)
        self.assertEqual((s, js), (403, {"error": "csrf"}))
        self.assertEqual(c.call("POST", "/api/hvac", {"power": "off"}, headers={"Content-Type": "application/json",
                                                                              "X-E4M": "0"})[0], 403)

    def test_get_never_changes_state(self):
        c, dev = self.authed()
        before = json.dumps(dev.hvac, sort_keys=True)
        for _, p in [r for r in self.SESSION_ROUTES if r[0] == "GET" and r[1] != "/api/events"]:
            c.call("GET", p + ("?power=off" if p == "/api/state" else ""))
        self.assertEqual(json.dumps(dev.hvac, sort_keys=True), before)

    def test_body_rules(self):
        c, _ = self.authed()
        s, js, _, _ = c.call("POST", "/api/hvac", headers={"X-E4M": "1", "Content-Type": "text/plain"}, raw=b'{"power":"off"}')
        self.assertEqual((s, js["error"]), (400, "json"))
        s, js, _, _ = c.call("POST", "/api/hvac", raw=b"{nope")
        self.assertEqual((s, js["error"]), (400, "json"))
        s, js, _, _ = c.call("POST", "/api/hvac", raw=b"[1]")
        self.assertEqual((s, js["error"]), (400, "json"))
        s, js, _, _ = c.call("POST", "/api/hvac", raw=b'{"power":"on","power":"off"}')
        self.assertEqual((s, js["error"]), (400, "json"))
        s, js, _, _ = c.call("POST", "/api/hvac", raw=b'{"power":"' + b"x" * 5000 + b'"}')
        self.assertEqual((s, js["error"]), (413, "too_large"))

    def test_unknown_and_wrong_method(self):
        c, _ = self.authed()
        s, js, _, _ = c.call("GET", "/api/nope")
        self.assertEqual((s, js), (404, {"error": "not_found"}))
        s, js, r, _ = c.call("DELETE", "/api/state", {})
        self.assertEqual((s, js), (405, {"error": "method"}))
        self.assertIn("GET", r.getheader("Allow"))
        s, js, r, _ = c.call("GET", "/api/hvac")
        self.assertEqual(s, 405)

    def test_lockout_after_five_failures_then_recovers(self):
        c, _ = self.server()
        for i in range(5):
            self.assertEqual(c.login("wrong")[0], 401, i)
        s, js, r = c.login(PW)
        self.assertEqual((s, js["error"]), (429, "locked"))
        self.assertGreaterEqual(int(r.getheader("Retry-After")), 1)
        time.sleep(0.45)
        self.assertEqual(c.login(PW)[0], 204)

    def test_lockout_doubles(self):
        c, dev = self.server()
        for _ in range(5):
            c.login("wrong")
        self.assertLessEqual(dev.guard.remaining("127.0.0.1"), 0.3)
        time.sleep(0.35)
        self.assertEqual(c.login("wrong")[0], 401)  # the sixth: twice as long
        self.assertGreater(dev.guard.remaining("127.0.0.1"), 0.45)
        self.assertLessEqual(dev.guard.remaining("127.0.0.1"), 0.6)

    def try_from(self, c, source, pw="wrong"):
        h = dict(H, **{"X-Mock-Source": source})
        return c.call("POST", "/api/login", {"password": pw}, headers=h)[0]

    def test_one_source_cannot_lock_out_another(self):
        c, dev = self.server(lockout_base=30.0)
        for _ in range(5):
            self.assertEqual(self.try_from(c, "a"), 401)
        self.assertEqual(self.try_from(c, "a", PW), 429)
        self.assertEqual(self.try_from(c, "b", PW), 204)
        self.assertEqual(self.try_from(c, "a", PW), 429)
        self.assertIn("login failed from a, source lock", [x["m"] for x in dev.logs])

    def test_backstop_locks_everyone_after_twenty_failures(self):
        c, dev = self.server(lockout_base=30.0)
        for i in range(19):
            self.assertEqual(self.try_from(c, f"h{i // 4}"), 401, i)
        self.assertEqual(self.try_from(c, "owner", PW), 204)  # restarts the count
        for i in range(20):
            self.assertEqual(self.try_from(c, f"g{i // 4}"), 401, i)
        s, js, r, _ = c.call("POST", "/api/login", {"password": PW})
        self.assertEqual((s, js["error"]), (429, "locked"))
        self.assertEqual(int(r.getheader("Retry-After")), 30)
        self.assertEqual(c.call("POST", "/mock/set", {"setup": True})[0], 200)  # the button
        self.assertEqual(c.login(PW)[0], 204)

    def test_guard_caps_and_eviction_match_the_firmware(self):
        g = mock_server.LoginGuard(mock_server.Options())
        for _ in range(40):
            g.fail("a")
        self.assertAlmostEqual(g.remaining("a"), 300, delta=1)
        self.assertEqual(g.remaining("fresh"), 0)  # one source alone locks nobody else
        for i in range(200):
            g.fail(f"r{i}")
        self.assertAlmostEqual(g.remaining("fresh"), 60, delta=1)  # the backstop cap
        g.clear()
        for _ in range(5):
            g.fail("locked")
        for i in range(1, 8):
            g.fail(f"s{i}")
        g.fail("s1")
        g.fail("new")  # evicts s2: the least recently used unlocked slot
        self.assertEqual(set(g.slots), {"locked", "new", "s1", "s3", "s4", "s5", "s6", "s7"})

    def test_only_the_first_five_failures_of_a_source_count_for_everyone(self):
        g = mock_server.LoginGuard(mock_server.Options())
        for _ in range(100):
            g.fail("pest")
        self.assertEqual((g.total[0], g.remaining("owner")), (5, 0))
        for i in range(300):
            g.fail(f"three{i % 3}")
        self.assertEqual(g.total[0], 20)  # 5 + 3 x 5: the backstop, once
        self.assertGreater(g.remaining("owner"), 0)
        g.success("pest")
        for _ in range(9):
            g.fail("pest")
        self.assertEqual(g.total[0], 5)  # a success lets it count again

    def test_password_change_shares_the_guard(self):
        c, _ = self.authed(lockout_base=30.0)
        body = {"current": "wrong-one", "new": "another secret"}
        for _ in range(5):
            self.assertEqual(c.call("PUT", "/api/auth/password", body)[0], 403)
        self.assertEqual(c.call("PUT", "/api/auth/password", body)[0], 429)
        self.assertEqual(c.login(PW)[0], 429)

    def test_cookie_attributes(self):
        c, _ = self.server()
        _, _, r = c.login()
        ck = r.getheader("Set-Cookie")
        self.assertRegex(ck, r"^sid=[0-9a-f]{32}; ")
        for part in ("HttpOnly", "SameSite=Strict", "Path=/"):
            self.assertIn(part, ck)

    def test_at_most_four_sessions(self):
        c, _ = self.server()
        cookies = []
        for _ in range(5):
            self.assertEqual(c.login()[0], 204)
            cookies.append(c.cookie)
        codes = [c.call("GET", "/api/state", headers=dict(H, Cookie=ck), auth=False)[0] for ck in cookies]
        self.assertEqual(codes, [401, 200, 200, 200, 200])

    def test_idle_expiry(self):
        c, _ = self.authed(idle_expiry=0.3)
        self.assertEqual(c.call("GET", "/api/state")[0], 200)
        time.sleep(0.45)
        self.assertEqual(c.call("GET", "/api/state")[0], 401)

    def test_logout_clears_session(self):
        c, _ = self.authed()
        s, _, r, _ = c.call("POST", "/api/logout", {})
        self.assertEqual(s, 204)
        self.assertEqual(c.call("GET", "/api/state")[0], 401)

    def test_secrets_are_never_returned(self):
        c, dev = self.authed()
        dev.cfg["net"]["psk"] = "SuperSecretPsk"
        dev.cfg["mqtt"]["password"] = "MqttSecret"
        for g in ("net", "mqtt", "unit", "env"):
            _, js, _, raw = c.call("GET", f"/api/config/{g}")
            self.assertNotIn(b"SuperSecretPsk", raw)
            self.assertNotIn(b"MqttSecret", raw)
        self.assertTrue(c.call("GET", "/api/config/net")[1]["psk_set"])
        self.assertTrue(c.call("GET", "/api/config/mqtt")[1]["password_set"])
        _, js, _, raw = c.call("PUT", "/api/config/net", {"psk": "AnotherSecret1"})
        self.assertNotIn(b"AnotherSecret1", raw)
        self.assertNotIn(b"password", c.call("GET", "/api/state")[3].replace(b"password_set", b""))


class StateAndCommands(Base):
    def test_hello_is_public(self):
        c, _ = self.server()
        s, js, _, _ = c.call("GET", "/api/hello")
        self.assertEqual(s, 200)
        self.assertEqual(set(js), {"name", "fw", "setup", "auth_required", "admin_set", "auth_fault", "lang"})
        self.assertTrue(js["auth_required"])
        self.assertTrue(js["admin_set"])
        self.assertFalse(js["setup"])
        c.login()
        self.assertFalse(c.call("GET", "/api/hello")[1]["auth_required"])

    def test_state_shape(self):
        c, _ = self.authed()
        s, js, _, _ = c.call("GET", "/api/state")
        self.assertEqual(set(js), {"hvac", "limits", "env", "net", "sys"})
        self.assertEqual(set(js["limits"]),
                         {"min", "max", "step", "heat", "extended", "display_f"})
        self.assertTrue(js["env"]["present"])
        for k in ("temperature", "humidity", "pressure", "dew_point", "abs_humidity", "gas_kohm", "iaq",
                  "iaq_accuracy", "valid"):
            self.assertIn(k, js["env"])
        self.assertFalse(js["hvac"]["stale"])
        self.assertEqual(js["sys"]["ota"], "idle")

    def test_no_env_sensor(self):
        c, _ = self.authed(no_env=True)
        self.assertEqual(c.call("GET", "/api/state")[1]["env"], {"present": False})

    def test_command_flow_and_events(self):
        c, dev = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        s, js, _, _ = c.call("POST", "/api/hvac", {"mode": "heat", "setpoint": 24, "fan": "3"})
        self.assertEqual(s, 202)
        cid = js["id"]
        self.assertIsInstance(cid, int)
        self.assertEqual(c.call("GET", "/api/state")[1]["hvac"]["mode"], "cool")
        h = sse.wait("hvac", lambda d: d["mode"] == "heat")
        self.assertEqual((h["setpoint"], h["fan"]), (24.0, "3"))
        self.assertEqual(sse.wait("cmd"), {"id": cid, "ok": True})
        self.assertEqual(c.call("GET", "/api/state")[1]["hvac"]["mode"], "heat")

    def test_case_insensitive_tokens(self):
        c, _ = self.authed()
        self.assertEqual(c.call("POST", "/api/hvac", {"mode": "COOL", "wide_vane": "SPLIT"})[0], 202)

    def test_validation_rejects_whole_message(self):
        c, dev = self.authed()
        cases = [
            ({"power": "maybe"}, "invalid", "power"), ({"mode": "turbo"}, "invalid", "mode"),
            ({"fan": 3}, "invalid", "fan"), ({"vane": "6"}, "invalid", "vane"),
            ({"wide_vane": "<<"}, "invalid", "wide_vane"), ({"setpoint": "22"}, "invalid", "setpoint"),
            ({"setpoint": True}, "invalid", "setpoint"), ({"setpoint": 15}, "range", "setpoint"),
            ({"setpoint": 32}, "range", "setpoint"), ({"setpoint": 22.5, "power": "off"}, "range", "setpoint"),
            ({"setpoint": 15.999}, "range", "setpoint"), ({}, "invalid", None), ({"unknown": 1}, "invalid", None),
        ]
        for body, code, field in cases:
            with self.subTest(body=body):
                s, js, _, _ = c.call("POST", "/api/hvac", body)
                self.assertEqual(s, 400)
                self.assertEqual(js["error"], code)
                self.assertEqual(js.get("field"), field)
        time.sleep(0.15)
        self.assertEqual(dev.hvac["power"], "on")

    def test_setpoint_bounds_and_half_steps(self):
        c, _ = self.authed()
        for sp in (16, 31):
            self.assertEqual(c.call("POST", "/api/hvac", {"setpoint": sp})[0], 202, sp)
        self.assertEqual(c.call("POST", "/api/hvac", {"setpoint": 16.5})[0], 400)
        c.call("PUT", "/api/config/unit", {"step": 0.5})
        self.assertEqual(c.call("POST", "/api/hvac", {"setpoint": 16.5})[0], 202)
        self.assertEqual(c.call("GET", "/api/state")[1]["limits"]["step"], 0.5)

    def test_limits_follow_the_display_unit(self):
        c, _ = self.authed()
        self.assertFalse(c.call("GET", "/api/state")[1]["limits"]["display_f"])
        c.call("PUT", "/api/config/unit", {"display_f": True})
        self.assertTrue(c.call("GET", "/api/state")[1]["limits"]["display_f"])
        c.call("PUT", "/api/config/unit", {"display_f": False})
        self.assertFalse(c.call("GET", "/api/state")[1]["limits"]["display_f"])

    def test_heat_unsupported(self):
        c, _ = self.authed()
        c.call("PUT", "/api/config/unit", {"heat_supported": False})
        s, js, _, _ = c.call("POST", "/api/hvac", {"mode": "heat"})
        self.assertEqual((s, js["field"]), (400, "mode"))
        self.assertFalse(c.call("GET", "/api/state")[1]["limits"]["heat"])

    def test_failing_commands_report_through_cmd_event(self):
        for fail in ("timeout", "mismatch", "unsupported"):
            with self.subTest(fail):
                c, _ = self.authed(fail_cmd=fail)
                sse = Sse(c.port, c.cookie)
                self.addCleanup(sse.close)
                sse.wait("state")
                _, js, _, _ = c.call("POST", "/api/hvac", {"power": "off"})
                self.assertEqual(sse.wait("cmd"), {"id": js["id"], "ok": False, "error": fail})
                self.assertEqual(c.call("GET", "/api/state")[1]["hvac"]["power"], "on")

    def test_link_down_fails_with_link(self):
        c, _ = self.authed(link_down=True)
        st = c.call("GET", "/api/state")[1]["hvac"]
        self.assertEqual((st["link"], st["stale"]), (False, True))
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        _, js, _, _ = c.call("POST", "/api/hvac", {"power": "off"})
        self.assertEqual(sse.wait("cmd")["error"], "link")

    def test_no_cmd_event_flag(self):
        c, _ = self.authed(no_cmd_event=True)
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        c.call("POST", "/api/hvac", {"power": "off"})
        sse.wait("hvac", lambda d: d["power"] == "off")
        with self.assertRaises(AssertionError):
            sse.wait("cmd", timeout=0.4)

    def test_remote_temp(self):
        c, _ = self.authed()
        self.assertEqual(c.call("POST", "/api/hvac/remote_temp", {"temp": 21.5})[0], 204)
        self.assertTrue(c.call("GET", "/api/state")[1]["hvac"]["remote_active"])
        self.assertEqual(c.call("POST", "/api/hvac/remote_temp", {"temp": None})[0], 204)
        self.assertFalse(c.call("GET", "/api/state")[1]["hvac"]["remote_active"])
        for bad in ({"temp": 9.9}, {"temp": 41.1}, {"temp": "x"}, {}):
            self.assertEqual(c.call("POST", "/api/hvac/remote_temp", bad)[0], 400, bad)

    def test_runtime_switches(self):
        c, _ = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        c.call("POST", "/mock/set", {"link": False}, auth=False)
        self.assertFalse(sse.wait("hvac")["link"])
        c.call("POST", "/mock/set", {"env_present": False}, auth=False)
        self.assertEqual(sse.wait("env"), {"present": False})
        c.call("POST", "/mock/set", {"expire_sessions": True}, auth=False)
        self.assertEqual(c.call("GET", "/api/state")[0], 401)


class Config(Base):
    def put(self, c, group, body):
        return c.call("PUT", f"/api/config/{group}", body)

    def test_roundtrip_and_partial_patch(self):
        c, _ = self.authed()
        s, js, _, _ = self.put(c, "mqtt", {"host": "broker.lan", "port": 8883})
        self.assertEqual(s, 200)
        self.assertEqual((js["host"], js["port"], js["user"]), ("broker.lan", 8883, ""))
        self.assertEqual(c.call("GET", "/api/config/mqtt")[1], js)

    def test_tls_and_the_ca_certificate(self):
        c, dev = self.authed()
        self.assertFalse(c.call("GET", "/api/config/mqtt")[1]["tls"])
        self.assertTrue(self.put(c, "mqtt", {"tls": True})[1]["tls"])
        self.assertEqual(self.put(c, "mqtt", {"tls": 1})[1]["field"], "tls")
        empty = {"set": False, "bytes": 0, "public": True}
        self.assertEqual(c.call("GET", "/api/config/mqtt/ca")[1], empty)
        pem = "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n"
        s, js, _, _ = self.put(c, "mqtt/ca", {"pem": pem})
        self.assertEqual((s, js), (200, {"set": True, "bytes": len(pem), "public": True}))
        for bad, code in (("x", "format"), (pem + "x", "format"), ("x" * 3584, "length"), (5, "invalid")):
            s, js, _, _ = self.put(c, "mqtt/ca", {"pem": bad})
            self.assertEqual((s, js["error"], js["field"]), (400, code, "pem"))
        self.assertEqual(dev.ca, pem)
        self.assertEqual(self.put(c, "mqtt/ca", {"pem": ""})[1], empty)

    def test_boundaries(self):
        c, _ = self.authed()
        cases = [
            ("mqtt", "port", [1, 65535], [0, 65536]), ("env", "interval_s", [10, 300], [9, 301]),
            ("unit", "min_c", [16, 31], [15, 32]), ("unit", "remote_temp_timeout_s", [30, 3600], [29, 3601]),
            ("env", "altitude_m", [-500, 5000], [-501, 5001]), ("env", "temp_offset_c", [-10, 10, 0.1], [-10.1, 10.1]),
        ]
        for group, key, good, bad in cases:
            for v in good:
                with self.subTest(group=group, key=key, v=v):
                    body = {key: v}
                    if key == "min_c":
                        body["max_c"] = 31
                    self.assertEqual(self.put(c, group, body)[0], 200)
            for v in bad:
                with self.subTest(group=group, key=key, bad=v):
                    s, js, _, _ = self.put(c, group, {key: v})
                    self.assertEqual((s, js["error"], js["field"]), (400, "range", key))

    def test_types_and_formats(self):
        c, _ = self.authed()
        bad = [
            ("mqtt", {"port": "1883"}, "invalid", "port"), ("mqtt", {"port": 1.5}, "invalid", "port"),
            ("mqtt", {"host": 5}, "invalid", "host"), ("mqtt", {"host": "x" * 65}, "length", "host"),
            ("mqtt", {"base_topic": "a/#"}, "format", "base_topic"), ("mqtt", {"base_topic": "/a"}, "format", "base_topic"),
            ("mqtt", {"base_topic": "a/"}, "format", "base_topic"), ("mqtt", {"discovery": "yes"}, "invalid", "discovery"),
            ("mqtt", {"discovery_prefix": "x" * 33}, "length", "discovery_prefix"),
            ("net", {"hostname": "-a"}, "format", "hostname"), ("net", {"hostname": "A"}, "format", "hostname"),
            ("net", {"hostname": ""}, "length", "hostname"), ("net", {"hostname": "x" * 33}, "length", "hostname"),
            ("net", {"ssid": "x" * 33}, "length", "ssid"), ("net", {"psk": "short"}, "length", "psk"),
            ("net", {"psk": "x" * 64}, "length", "psk"), ("net", {"psk": "a" * 64}, "length", "psk"),
            ("net", {"psk": "passw\u00f6rd"}, "format", "psk"), ("net", {"ntp_server": "x" * 65}, "length", "ntp_server"),
            ("unit", {"step": 0.25}, "range", "step"), ("unit", {"display_f": 1}, "invalid", "display_f"),
            ("unit", {"min_c": 25, "max_c": 20}, "cross", "max_c"), ("env", {"temp_offset_c": 0.25}, "format", "temp_offset_c"),
        ]
        for group, body, code, field in bad:
            with self.subTest(group=group, body=body):
                s, js, _, _ = self.put(c, group, body)
                self.assertEqual((s, js["error"], js["field"]), (400, code, field))

    def test_patch_is_atomic(self):
        c, _ = self.authed()
        before = c.call("GET", "/api/config/mqtt")[1]
        s, _, _, _ = self.put(c, "mqtt", {"host": "changed", "port": 0})
        self.assertEqual(s, 400)
        self.assertEqual(c.call("GET", "/api/config/mqtt")[1], before)

    def test_unknown_keys_ignored(self):
        c, _ = self.authed()
        s, js, _, _ = self.put(c, "env", {"altitude_m": 100, "bogus": 1})
        self.assertEqual(s, 200)
        self.assertNotIn("bogus", js)

    def test_secret_semantics(self):
        c, dev = self.authed()
        self.assertTrue(self.put(c, "mqtt", {"password": "pw1"})[1]["password_set"])
        self.assertTrue(self.put(c, "mqtt", {"host": "h"})[1]["password_set"])
        self.assertEqual(dev.cfg["mqtt"]["password"], "pw1")
        self.assertFalse(self.put(c, "mqtt", {"clear_password": True})[1]["password_set"])
        self.assertTrue(self.put(c, "net", {"psk": "12345678"})[1]["psk_set"])
        self.assertFalse(self.put(c, "net", {"clear_psk": True})[1]["psk_set"])
        self.assertEqual(self.put(c, "net", {"clear_psk": "yes"})[0], 400)

    def test_password_change(self):
        c, dev = self.authed()
        other = Client(c.port)
        other.login()
        s, js, _, _ = c.call("PUT", "/api/auth/password", {"current": "bad", "new": "newpassword1"})
        self.assertEqual((s, js["error"], js["field"]), (403, "forbidden", "current"))
        for new, code in (("short", "length"), ("x" * 65, "length"), ("abc\ndefgh", "format")):
            s, js, _, _ = c.call("PUT", "/api/auth/password", {"current": PW, "new": new})
            self.assertEqual((s, js["error"], js["field"]), (400, code, "new"), new)
        self.assertEqual(c.call("PUT", "/api/auth/password", {"current": PW})[0], 400)
        self.assertEqual(c.call("PUT", "/api/auth/password", {"current": PW, "new": "newpassword1"})[0], 204)
        self.assertEqual(c.call("GET", "/api/state")[0], 200)
        self.assertEqual(other.call("GET", "/api/state")[0], 401)
        self.assertEqual(Client(c.port).login(PW)[0], 401)
        time.sleep(0.01)
        self.assertEqual(Client(c.port).login("newpassword1")[0], 204)

    def test_debug_and_log(self):
        c, _ = self.authed()
        s, js, _, _ = c.call("PUT", "/api/debug", {})
        self.assertEqual(js, {"mqtt_log": False, "packets": False, "log_level": "info"})
        s, js, _, _ = c.call("PUT", "/api/debug", {"packets": True, "log_level": "DEBUG"})
        self.assertEqual((js["packets"], js["log_level"]), (True, "debug"))
        self.assertEqual(c.call("PUT", "/api/debug", {"log_level": "loud"})[0], 400)
        self.assertEqual(c.call("PUT", "/api/debug", {"mqtt_log": 1})[0], 400)
        _, js, _, _ = c.call("GET", "/api/log?since=0")
        self.assertTrue(js["lines"])
        first = js["lines"][0]
        self.assertEqual(set(first), {"n", "t", "l", "m"})
        _, js2, _, _ = c.call("GET", f"/api/log?since={js['seq']}")
        self.assertEqual(js2["lines"], [])
        self.assertEqual(c.call("GET", "/api/log?since=abc")[0], 400)


class DemandConfig(Base):
    DEFAULTS = {"vent_iaq_on": 150, "vent_iaq_off": 100, "vent_rh_on": 60, "vent_rh_off": 53,
                "humid_rh_on": 37, "humid_rh_off": 44, "demand_dwell_s": 900}

    def put(self, c, body):
        return c.call("PUT", "/api/config/env", body)

    def get(self, c):
        return c.call("GET", "/api/config/env")[1]

    def test_defaults(self):
        c, _ = self.authed()
        js = self.get(c)
        self.assertEqual({k: js[k] for k in self.DEFAULTS}, self.DEFAULTS)

    def test_boundaries(self):
        c, _ = self.authed()
        # key: (min with companions, max with companions, below min, above max)
        cases = {
            "vent_iaq_on": ({"vent_iaq_on": 50, "vent_iaq_off": 25}, {"vent_iaq_on": 400}, 49, 401),
            "vent_iaq_off": ({"vent_iaq_off": 25}, {"vent_iaq_off": 350, "vent_iaq_on": 400}, 24, 351),
            "vent_rh_on": ({"vent_rh_on": 50, "vent_rh_off": 40}, {"vent_rh_on": 90}, 49, 91),
            "vent_rh_off": ({"vent_rh_off": 40}, {"vent_rh_off": 85, "vent_rh_on": 90}, 39, 86),
            "humid_rh_on": ({"humid_rh_on": 15}, {"humid_rh_on": 50, "humid_rh_off": 60}, 14, 51),
            "humid_rh_off": ({"humid_rh_off": 20, "humid_rh_on": 15}, {"humid_rh_off": 60}, 19, 61),
            "demand_dwell_s": ({"demand_dwell_s": 0}, {"demand_dwell_s": 3600}, -1, 3601),
        }
        self.assertEqual(set(cases), set(self.DEFAULTS))
        for key, (low, high, below, above) in cases.items():
            for body in (low, high):
                with self.subTest(body=body):
                    self.assertEqual(self.put(c, self.DEFAULTS)[0], 200)
                    s, js, _, _ = self.put(c, body)
                    self.assertEqual(s, 200, js)
                    self.assertEqual(js[key], body[key])
            for v in (below, above):
                with self.subTest(key=key, bad=v):
                    s, js, _, _ = self.put(c, {key: v})
                    self.assertEqual((s, js["error"], js["field"]), (400, "range", key))

    def test_cross_rules_use_the_stored_partner(self):
        c, _ = self.authed()
        cases = [  # the error names `off` when it was sent, else `on`
            ({"vent_iaq_off": 150}, "vent_iaq_off"), ({"vent_iaq_on": 100}, "vent_iaq_on"),
            ({"vent_rh_off": 60}, "vent_rh_off"), ({"vent_rh_on": 53}, "vent_rh_on"),
            ({"humid_rh_off": 37}, "humid_rh_off"), ({"humid_rh_on": 44}, "humid_rh_on"),
            ({"vent_iaq_on": 120, "vent_iaq_off": 130}, "vent_iaq_off"),
            ({"altitude_m": 1, "vent_rh_on": 50}, "vent_rh_on"),
        ]
        for body, field in cases:
            with self.subTest(body=body):
                s, js, _, _ = self.put(c, body)
                self.assertEqual((s, js["error"], js["field"]), (400, "cross", field))
        self.assertEqual(self.put(c, {"vent_iaq_on": 90, "vent_iaq_off": 80})[0], 200)

    def test_types_and_atomicity(self):
        c, _ = self.authed()
        before = self.get(c)
        for v in ("65", 65.5, True, None):
            with self.subTest(v=v):
                s, js, _, _ = self.put(c, {"vent_rh_on": v})
                self.assertEqual((s, js["error"], js["field"]), (400, "invalid", "vent_rh_on"))
        self.assertEqual(self.put(c, {"altitude_m": 50, "vent_rh_off": 70})[0], 400)
        self.assertEqual(self.get(c), before)


class OutdoorConfig(Base):
    def put(self, c, group, body):
        return c.call("PUT", f"/api/config/{group}", body)

    def test_defaults(self):
        c, _ = self.authed()
        env = c.call("GET", "/api/config/env")[1]
        self.assertEqual({k: env[k] for k in ("out_src", "out_topic", "out_url", "out_path", "out_poll_min",
                                              "out_max_age_min", "wall_factor_pct", "season_on",
                                              "winter_from", "winter_to")},
                         {"out_src": "none", "out_topic": "", "out_url": "", "out_path": ".temperature",
                          "out_poll_min": 10, "out_max_age_min": 120, "wall_factor_pct": 70,
                          "season_on": False, "winter_from": 11, "winter_to": 3})
        net = c.call("GET", "/api/config/net")[1]
        self.assertEqual((net["tz_offset_min"], net["tz_dst"]), (0, "none"))

    def test_a_source_needs_its_topic_or_url(self):
        c, _ = self.authed()
        s, js, _, _ = self.put(c, "env", {"out_src": "mqtt"})
        self.assertEqual((s, js["field"]), (400, "out_topic"))
        s, js, _, _ = self.put(c, "env", {"out_src": "rest"})
        self.assertEqual((s, js["field"]), (400, "out_url"))
        s, js, _, _ = self.put(c, "env", {"out_src": "MQTT", "out_topic": "garden/temp"})
        self.assertEqual((s, js["out_src"]), (200, "mqtt"))
        s, js, _, _ = self.put(c, "env", {"out_src": "rest", "out_url": "https://example.org/w?k=1"})
        self.assertEqual((s, js["out_src"]), (200, "rest"))
        self.assertEqual(self.put(c, "env", {"out_src": "none"})[0], 200)

    def test_text_fields_are_checked(self):
        c, _ = self.authed()
        cases = [
            ({"out_topic": "a/+/b"}, "format", "out_topic"), ({"out_topic": "a//b"}, "format", "out_topic"),
            ({"out_topic": "$SYS/x"}, "format", "out_topic"), ({"out_topic": "a/"}, "format", "out_topic"),
            ({"out_topic": "t" * 65}, "length", "out_topic"),
            ({"out_url": "ftp://h/x"}, "format", "out_url"), ({"out_url": "http://"}, "format", "out_url"),
            ({"out_url": "http://h/a b"}, "format", "out_url"), ({"out_url": "h" * 193}, "length", "out_url"),
            ({"out_path": ".a["}, "format", "out_path"), ({"out_path": "x" * 33}, "length", "out_path"),
            ({"out_src": "ftp"}, "invalid", "out_src"), ({"out_src": 1}, "invalid", "out_src"),
            ({"out_topic": 5}, "invalid", "out_topic"), ({"season_on": 1}, "invalid", "season_on"),
        ]
        for body, err, field in cases:
            with self.subTest(body=body):
                s, js, _, _ = self.put(c, "env", body)
                self.assertEqual((s, js["error"], js["field"]), (400, err, field))
        s, js, _, _ = self.put(c, "env", {"out_path": ".current.temperature_2m", "out_topic": "a/b"})
        self.assertEqual((s, js["out_path"]), (200, ".current.temperature_2m"))

    def test_numbers_have_their_bounds(self):
        c, _ = self.authed()
        for key, (lo, hi, _) in mock_server.OUTDOOR_FIELDS.items():
            for v in (lo, hi):
                with self.subTest(key=key, ok=v):
                    s, js, _, _ = self.put(c, "env", {key: v})
                    self.assertEqual((s, js[key]), (200, v))
            for v in (lo - 1, hi + 1):
                with self.subTest(key=key, bad=v):
                    s, js, _, _ = self.put(c, "env", {key: v})
                    self.assertEqual((s, js["error"], js["field"]), (400, "range", key))

    def test_time_zone_in_quarter_hours_and_dst_tokens(self):
        c, _ = self.authed()
        for v in (-720, -210, 0, 345, 840):
            self.assertEqual(self.put(c, "net", {"tz_offset_min": v})[1]["tz_offset_min"], v)
        for v in (-735, 855):
            s, js, _, _ = self.put(c, "net", {"tz_offset_min": v})
            self.assertEqual((s, js["error"]), (400, "range"))
        for v in (1, -14, 100):
            s, js, _, _ = self.put(c, "net", {"tz_offset_min": v})
            self.assertEqual((s, js["error"], js["field"]), (400, "format", "tz_offset_min"))
        for v in ("eu", "US", "au", "nz", "none"):
            self.assertEqual(self.put(c, "net", {"tz_dst": v})[1]["tz_dst"], v.lower())
        for v in ("xx", 1, ""):
            s, js, _, _ = self.put(c, "net", {"tz_dst": v})
            self.assertEqual((s, js["error"], js["field"]), (400, "invalid", "tz_dst"))

    def test_time_format_is_24_hour_until_switched(self):
        c, _ = self.authed()
        self.assertIs(c.call("GET", "/api/config/net")[1]["clock_12h"], False)
        self.assertIs(c.call("GET", "/api/state")[1]["sys"]["time"]["clock_12h"], False)
        s, js, _, _ = self.put(c, "net", {"clock_12h": True})
        self.assertEqual((s, js["clock_12h"]), (200, True))
        self.assertIs(c.call("GET", "/api/state")[1]["sys"]["time"]["clock_12h"], True)
        for v in ("12", 1, None):
            with self.subTest(v=v):
                s, js, _, _ = self.put(c, "net", {"clock_12h": v})
                self.assertEqual((s, js["error"], js["field"]), (400, "invalid", "clock_12h"))

    def test_state_shows_the_clock_and_the_outdoor_value(self):
        c, _ = self.authed()
        self.assertEqual(self.put(c, "net", {"tz_offset_min": 60})[0], 200)
        st = c.call("GET", "/api/state")[1]
        self.assertEqual(st["sys"]["time"]["offset_min"], 60)
        self.assertAlmostEqual(st["sys"]["time"]["epoch"], time.time(), delta=5)
        self.assertNotIn("outdoor", st["env"])
        self.assertEqual(self.put(c, "env", {"out_src": "mqtt", "out_topic": "x/y"})[0], 200)
        self.assertIn("outdoor", c.call("GET", "/api/state")[1]["env"])


class PublicState(Base):
    """rest-api.md: net.public_state lets anyone on the station side GET /api/state."""
    STA = {"X-Mock-Iface": "sta"}
    AP = {"X-Mock-Iface": "ap"}

    def put(self, c, body):
        return c.call("PUT", "/api/config/net", body)

    def anon(self, c, path="/api/state", method="GET", **hdr):
        return c.call(method, path, None if method == "GET" else {}, headers=dict(H, **hdr), auth=False)

    def test_off_by_default_and_visible_in_the_net_config(self):
        c, _ = self.authed()
        self.assertIs(c.call("GET", "/api/config/net")[1]["public_state"], False)
        self.assertEqual(self.anon(c)[:2], (401, {"error": "auth"}))

    def test_on_gives_the_same_state_without_a_session(self):
        c, _ = self.authed()
        s, js, _, _ = self.put(c, {"public_state": True})
        self.assertEqual((s, js["public_state"]), (200, True))
        s, open_js, _, _ = self.anon(c)
        self.assertEqual(s, 200)
        owner = c.call("GET", "/api/state")[1]
        self.assertEqual(sorted(open_js), sorted(owner))
        self.assertEqual(open_js["env"]["ventilate"], owner["env"]["ventilate"])

    def test_only_the_station_side_and_only_reads_open(self):
        c, _ = self.authed()
        self.put(c, {"public_state": True})
        self.assertEqual(self.anon(c, **self.STA)[0], 200)
        self.assertEqual(self.anon(c, **self.AP)[0], 401)
        for m, p in [("GET", "/api/events"), ("GET", "/api/config/net"), ("GET", "/api/config/env"),
                     ("GET", "/api/log"), ("POST", "/api/hvac"), ("PUT", "/api/config/net"),
                     ("POST", "/api/reboot"), ("POST", "/api/ota")]:
            with self.subTest(m=m, p=p):
                self.assertEqual(self.anon(c, p, m)[:2], (401, {"error": "auth"}))

    def test_switching_off_closes_at_once(self):
        c, _ = self.authed()
        self.put(c, {"public_state": True})
        self.assertEqual(self.anon(c)[0], 200)
        self.put(c, {"public_state": False})
        self.assertEqual(self.anon(c)[0], 401)

    def test_it_must_be_a_boolean(self):
        c, dev = self.authed()
        for v in ["yes", 1, None, []]:
            with self.subTest(v=v):
                s, js, _, _ = self.put(c, {"public_state": v})
                self.assertEqual((s, js["error"], js["field"]), (400, "invalid", "public_state"))
        self.assertIs(dev.cfg["net"]["public_state"], False)


class HumidityGate(Base):
    def env(self, c):
        return c.call("GET", "/api/state")[1]["env"]

    def put(self, c, group, body):
        return c.call("PUT", f"/api/config/{group}", body)

    def test_nothing_configured_says_so(self):
        c, _ = self.authed()
        self.assertEqual(self.env(c)["vent_rh"], "no_source")

    def test_an_outdoor_source_opens_or_closes_the_gate_by_the_dew_point(self):
        c, _ = self.authed()
        self.assertEqual(self.put(c, "env", {"out_src": "mqtt", "out_topic": "x/y"})[0], 200)
        env = self.env(c)
        self.assertEqual(env["vent_rh"], "active" if env["outdoor"] < env["dew_point"] else "warm")

    def test_the_season_opens_the_gate_only_in_the_winter_months(self):
        c, _ = self.authed()
        month = time.gmtime().tm_mon
        other = month % 12 + 1
        self.assertEqual(self.put(c, "env", {"season_on": True, "winter_from": month, "winter_to": month})[0], 200)
        self.assertEqual(self.env(c)["vent_rh"], "active")
        self.assertEqual(self.put(c, "env", {"winter_from": other, "winter_to": other})[0], 200)
        self.assertEqual(self.env(c)["vent_rh"], "summer")

    def test_no_sensor_no_gate(self):
        c, _ = self.authed()
        self.assertEqual(c.call("POST", "/mock/set", {"env_present": False}, auth=False)[0], 200)
        self.assertNotIn("vent_rh", self.env(c))


class DemandFlags(Base):
    def env(self, c):
        return c.call("GET", "/api/state")[1]["env"]

    def force(self, c, body):
        return c.call("POST", "/mock/set", body, auth=False)

    def test_state_carries_both_booleans(self):
        c, _ = self.authed()
        env = self.env(c)
        self.assertIs(env["ventilate"], False)
        self.assertIs(env["humidify"], False)

    def test_forcing_omitting_and_releasing(self):
        c, _ = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        self.assertEqual(self.force(c, {"ventilate": True, "humidify": None})[0], 200)
        ev = sse.wait("env", lambda d: d.get("ventilate") is True)
        self.assertNotIn("humidify", ev)
        self.assertNotIn("humidify", self.env(c))
        self.force(c, {"ventilate": "auto", "humidify": True})
        env = self.env(c)
        self.assertEqual((env["ventilate"], env["humidify"]), (False, True))

    def test_force_rejects_other_values_and_applies_nothing(self):
        c, dev = self.authed()
        for v in (1, 0, "yes", [], {}):
            with self.subTest(v=v):
                s, js, _, _ = self.force(c, {"humidify": v, "link": False})
                self.assertEqual((s, js["field"]), (400, "humidify"))
        self.assertTrue(dev.link_flag)
        self.assertIs(self.env(c)["humidify"], False)

    def test_no_sensor_has_no_flags(self):
        c, _ = self.authed(no_env=True)
        self.force(c, {"ventilate": True})
        self.assertEqual(self.env(c), {"present": False})

    def test_simulation_loop_announces_a_change(self):
        c, dev = self.authed()
        self.assertEqual(c.call("PUT", "/api/config/env", {"demand_dwell_s": 0})[0], 200)
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        dev.env["humidity"] = 75.0
        sse.wait("env", lambda d: d.get("ventilate") is True)


class DemandSimulation(unittest.TestCase):
    """Device without its threads: the clock and the readings are the test's."""

    def device(self, dwell=0):
        dev = mock_server.Device(mock_server.Options(password=PW, quiet=True, seed=1))
        dev.cfg["env"]["demand_dwell_s"] = dwell
        return dev

    def at(self, dev, key, rh=None, iaq=None, now=0.0):
        if rh is not None:
            dev.env["humidity"] = rh
        if iaq is not None:
            dev.env["iaq"] = iaq
        dev.demand_step(now)
        return dev.demand_value(key)

    def test_ventilate_on_humidity_with_hysteresis(self):
        dev = self.device()
        for rh, want in ((59.9, False), (60.0, True), (53.1, True), (53.0, False), (59.9, False)):
            with self.subTest(rh=rh):
                self.assertIs(self.at(dev, "ventilate", rh=rh), want)

    def test_ventilate_on_air_quality_with_hysteresis(self):
        dev = self.device()
        for iaq, want in ((149, False), (150, True), (101, True), (100, False), (149, False)):
            with self.subTest(iaq=iaq):
                self.assertIs(self.at(dev, "ventilate", iaq=iaq), want)

    def test_ventilate_stays_on_while_either_reading_is_above_off(self):
        dev = self.device()
        self.assertTrue(self.at(dev, "ventilate", rh=70, iaq=200))
        self.assertTrue(self.at(dev, "ventilate", rh=40))
        self.assertTrue(self.at(dev, "ventilate", rh=62, iaq=50))
        self.assertFalse(self.at(dev, "ventilate", rh=40))

    def test_uncalibrated_air_quality_is_ignored(self):
        dev = self.device()
        dev.env["iaq_accuracy"] = 1
        self.assertFalse(self.at(dev, "ventilate", iaq=300))

    def test_humidify_on_dry_air_with_hysteresis(self):
        dev = self.device()
        for rh, want in ((37.1, False), (37.0, True), (43.9, True), (44.0, False), (37.1, False)):
            with self.subTest(rh=rh):
                self.assertIs(self.at(dev, "humidify", rh=rh), want)

    def test_dwell_applies_in_both_directions(self):
        dev = self.device(dwell=300)
        self.assertFalse(self.at(dev, "ventilate", rh=70, now=0))
        self.assertFalse(self.at(dev, "ventilate", now=299.9))
        self.assertTrue(self.at(dev, "ventilate", now=300))
        self.assertTrue(self.at(dev, "ventilate", rh=50, now=400))
        self.assertTrue(self.at(dev, "ventilate", now=699.9))
        self.assertFalse(self.at(dev, "ventilate", now=700))

    def test_a_bounce_restarts_the_hold_time(self):
        dev = self.device(dwell=300)
        self.at(dev, "humidify", rh=30, now=0)
        self.at(dev, "humidify", rh=50, now=100)
        self.assertFalse(self.at(dev, "humidify", rh=30, now=200))
        self.assertFalse(self.at(dev, "humidify", now=400))
        self.assertTrue(self.at(dev, "humidify", now=500))

    def test_losing_the_sensor_starts_over(self):
        dev = self.device()
        self.assertTrue(self.at(dev, "ventilate", rh=70))
        dev.flags["env_present"] = False
        self.assertFalse(dev.demand_step(1))
        dev.flags["env_present"] = True
        self.assertIs(dev.demand["ventilate"], False)

    def test_step_reports_only_changes(self):
        dev = self.device()
        self.assertFalse(dev.demand_step(0))
        dev.env["humidity"] = 70
        self.assertTrue(dev.demand_step(1))
        self.assertFalse(dev.demand_step(2))

    def test_thresholds_follow_the_config(self):
        dev = self.device()
        dev.cfg["env"].update(vent_rh_on=50, vent_rh_off=45)
        self.assertTrue(self.at(dev, "ventilate", rh=50))


class Sessions(Base):
    def test_sse_stream_basics_and_ping(self):
        c, _ = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        self.assertEqual(sse.resp.getheader("Content-Type"), "text/event-stream")
        st = sse.wait("state")
        self.assertEqual(set(st), {"hvac", "limits", "env", "net", "sys"})
        sse.wait("ping")

    def test_fourth_stream_drops_the_oldest(self):
        c, dev = self.authed()
        streams = [Sse(c.port, c.cookie) for _ in range(4)]
        for s in streams:
            self.addCleanup(s.close)
        self.assertTrue(streams[0].closed.wait(3))
        self.assertFalse(streams[3].closed.is_set())
        self.assertLessEqual(len(dev.clients), 3)

    def test_log_events_arrive(self):
        c, _ = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        c.call("PUT", "/api/config/env", {"altitude_m": 5})
        line = sse.wait("log", lambda d: "env" in d["m"])
        self.assertEqual(set(line), {"n", "t", "l", "m"})

    def test_stream_ends_with_its_session(self):
        # Logout, password change and expiry close the stream; the stream
        # itself does not keep the session alive (idle expiry counts requests).
        c, dev = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        self.assertEqual(c.call("POST", "/api/logout", {})[0], 204)
        self.assertTrue(sse.closed.wait(2))
        c2, dev2 = self.authed(idle_expiry=0.6)
        sse2 = Sse(c2.port, c2.cookie)
        self.addCleanup(sse2.close)
        sse2.wait("state")
        self.assertTrue(sse2.closed.wait(3), "an open stream kept an idle session alive")

    def test_reboot_goes_down_and_invalidates_sessions(self):
        c, dev = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        self.assertEqual(c.call("POST", "/api/reboot", {})[0], 202)
        # The restart is announced with a last frame; then the stream ends,
        # before the device is gone.
        self.assertEqual(sse.wait("reboot"), {})
        self.assertTrue(sse.closed.wait(3))
        time.sleep(0.15)
        with self.assertRaises((http.client.HTTPException, OSError)):
            c.call("GET", "/api/hello")
        time.sleep(0.5)
        self.assertEqual(c.call("GET", "/api/hello")[0], 200)
        self.assertEqual(c.call("GET", "/api/state")[0], 401)
        self.assertEqual(dev.cfg["mqtt"]["host"], "mqtt.local")

    def test_factory_reset_needs_confirm_and_enters_setup(self):
        c, dev = self.authed()
        for bad in ({}, {"confirm": "yes"}, {"confirm": True}):
            self.assertEqual(c.call("POST", "/api/factory-reset", bad)[0], 400)
        self.assertEqual(c.call("POST", "/api/factory-reset", {"confirm": "reset"})[0], 202)
        time.sleep(0.6)
        s, js, _, _ = c.call("GET", "/api/hello")
        self.assertTrue(js["setup"])
        self.assertEqual(c.login(PW)[0], 401)


def head(path, length, method="POST", **headers):
    """Request headers declaring `length` body bytes that are not sent."""
    h = {"Host": "x", "Content-Type": "application/json", "X-E4M": "1", "Content-Length": str(length),
         **headers}
    lines = "".join(f"{k}: {v}\r\n" for k, v in h.items() if v is not None)
    return f"{method} {path} HTTP/1.1\r\n{lines}\r\n".encode()


class BeforeTheBody(Base):
    """rest-api.md "Time limits": the head decides, no body byte is waited for."""

    def exchange(self, port, request, timeout=4.0):
        """(status line or '', seconds until the reply or the close, the whole reply)."""
        s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.addCleanup(s.close)
        t0 = time.monotonic()
        s.sendall(request)
        got = b""
        try:
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                got += chunk
        except ConnectionResetError:
            pass
        return got.split(b"\r\n")[0].decode(), time.monotonic() - t0, got

    def test_refusals_arrive_without_the_body(self):
        c, dev = self.server(setup="closed")
        cases = [
            (head("/api/debug", 4096, "PUT"), "401"), (head("/api/ota", 10 ** 6), "401"),
            (head("/api/login", 100, **{"X-E4M": None}), "403"), (head("/api/setup", 100), "403"),
            (head("/api/login", 1537), "413"), (head("/api/nope", 100), "404"),
            (head("/api/state", 100, "PUT"), "405"),
            (head("/api/login", 100, **{"Content-Type": "text/plain"}), "400"),
        ]
        for request, status in cases:
            with self.subTest(request=request.split(b"\r\n")[0], status=status):
                line, took, whole = self.exchange(c.port, request)
                self.assertIn(f" {status} ", line)
                self.assertLess(took, 0.9)
                self.assertIn(b"Connection: close", whole)

    def test_a_locked_source_and_a_full_setup_limit_are_refused_without_the_body(self):
        c, _ = self.server(setup="first", lockout_base=30.0)
        for _ in range(5):
            c.call("POST", "/api/setup", {})
        line, took, _ = self.exchange(c.port, head("/api/setup", 100))
        self.assertIn(" 429 ", line)
        self.assertLess(took, 0.9)
        c2, _ = self.server(lockout_base=30.0)
        for _ in range(5):
            c2.login("wrong")
        line, took, whole = self.exchange(c2.port, head("/api/login", 100))
        self.assertIn(" 429 ", line)
        self.assertIn(b"Retry-After: 30", whole)
        self.assertLess(took, 0.9)

    def test_a_get_never_waits_for_a_declared_body(self):
        c, _ = self.server()
        for path in ("/api/hello", "/", "/some/spa/route"):
            with self.subTest(path=path):
                line, took, _ = self.exchange(c.port, head(path, 4096, "GET"))
                self.assertIn(" 200 ", line)
                self.assertLess(took, 0.9)

    def test_a_public_body_gets_one_second_and_an_authenticated_one_three(self):
        c, _ = self.authed()
        line, took, _ = self.exchange(c.port, head("/api/login", 100) + b"{")
        self.assertIn(" 408 ", line)
        self.assertTrue(0.8 <= took <= 1.8, took)
        line, took, _ = self.exchange(c.port, head("/api/debug", 100, "PUT", Cookie=c.cookie) + b"{", timeout=8)
        self.assertIn(" 408 ", line)
        self.assertTrue(2.5 <= took <= 3.8, took)

    def test_the_public_cap_and_the_largest_requests(self):
        self.assertEqual((mock_server.PUBLIC_MAX_BODY, mock_server.PUBLIC_BODY_BUDGET), (1536, 1.0))
        c, _ = self.server(setup="first")

        def escaped(s):
            return "".join(f"\\u{ord(ch):04x}" for ch in s)
        raw = ('{"ssid":"%s","psk":"%s","hostname":"%s","admin_password":"%s"}' % (
            escaped("s" * 32), escaped("k" * 63), escaped("h" * 32), escaped("p" * 64))).encode()
        self.assertTrue(1024 < len(raw) <= 1536, len(raw))
        self.assertEqual(c.call("POST", "/api/setup", raw=raw)[0], 202)
        pad = b'{"password":"' + b"x" * (1537 - 15) + b'"}'
        self.assertEqual(c.call("POST", "/api/login", raw=pad)[0], 413)
        self.assertEqual(c.call("POST", "/api/login", raw=pad[:-3] + b'"}')[0], 401)


class SetupMode(Base):
    def test_first_boot_flow(self):
        c, dev = self.server(setup="first")
        hello = c.call("GET", "/api/hello")[1]
        self.assertTrue(hello["setup"] and hello["auth_required"])
        self.assertFalse(hello["admin_set"])  # first boot: the setup form asks for one
        self.assertEqual(c.login("anything")[0], 401)
        s, js, _, _ = c.call("GET", "/api/wifi/scan", headers={})
        self.assertEqual(s, 200)
        for _ in range(30):
            if not js["scanning"]:
                break
            time.sleep(0.05)
            js = c.call("GET", "/api/wifi/scan", headers={})[1]
        self.assertEqual([a["ssid"] for a in js["aps"]][:2], ["Home-WiFi", "Über-Netz"])
        self.assertEqual(len({a["ssid"] for a in js["aps"]}), 4 + 0 if len(js["aps"]) == 5 else len(js["aps"]))
        for a in js["aps"]:
            self.assertEqual(set(a), {"ssid", "rssi", "secure"})
        body = {"ssid": "Home-WiFi", "psk": "wifipassword", "hostname": "kitchen", "admin_password": "adminpass1"}
        self.assertEqual(c.call("POST", "/api/setup", body)[0], 202)
        self.assertEqual(dev.cfg["net"]["hostname"], "kitchen")
        time.sleep(0.4)
        self.assertFalse(c.call("GET", "/api/hello")[1]["setup"])
        self.assertEqual(c.call("GET", "/api/wifi/scan", headers={})[0], 403)
        self.assertEqual(c.login("adminpass1")[0], 204)

    def hello_flags(self, c, **headers):
        js = c.call("GET", "/api/hello", headers=headers)[1]
        return {k: js[k] for k in ("setup", "admin_set", "auth_fault", "auth_required")}

    CLOSED = {"setup": False, "admin_set": False, "auth_fault": False, "auth_required": True}

    def test_unclaimed_with_a_closed_window(self):
        c, _ = self.server(setup="closed")
        self.assertEqual(self.hello_flags(c), self.CLOSED)
        self.assertEqual(c.call("GET", "/api/wifi/scan", headers={})[0], 403)
        body = {"ssid": "net", "psk": "wifipassword", "admin_password": "adminpass1"}
        self.assertEqual(c.call("POST", "/api/setup", body)[0], 403)
        # The AP stays up while nobody owns the device: probes still redirect.
        s, _, r, _ = c.call("GET", "/generate_204", headers={})
        self.assertEqual((s, r.getheader("Location")), (302, "http://192.168.4.1/"))
        self.assertEqual(c.call("POST", "/mock/set", {"setup": True})[0], 200)  # the button
        self.assertTrue(self.hello_flags(c)["setup"])
        self.assertEqual(c.call("POST", "/api/setup", body)[0], 202)

    def test_the_window_can_run_out(self):
        c, _ = self.server(setup="first")
        c.call("POST", "/mock/set", {"setup": False})
        self.assertEqual(self.hello_flags(c), self.CLOSED)
        self.assertTrue(c.call("GET", "/mock/state")[1]["ap"])
        c2, _ = self.server(setup="button")  # claimed: the AP closes with the window
        c2.call("POST", "/mock/set", {"setup": False})
        self.assertFalse(c2.call("GET", "/mock/state")[1]["ap"])

    def test_station_visitor_during_an_open_window_sees_the_closed_state(self):
        c, _ = self.server(setup="first")
        self.assertEqual(self.hello_flags(c, **{"X-Mock-Iface": "sta"}), self.CLOSED)

    def test_closed_flag_is_a_command_line_choice(self):
        self.assertEqual(mock_server.parse_args(["--setup", "closed"]).setup, "closed")

    def test_setup_is_rate_limited_and_the_button_clears_it(self):
        c, _ = self.server(setup="first", setup_rate_window=0.5)
        for i in range(5):
            raw = b"nonsense" if i % 2 else b"{}"  # junk counts as an attempt too
            self.assertEqual(c.call("POST", "/api/setup", raw=raw)[0], 400, i)
        ok = {"ssid": "net", "psk": "wifipassword", "admin_password": "adminpass1"}
        s, js, r, _ = c.call("POST", "/api/setup", ok)
        self.assertEqual((s, js["error"]), (429, "locked"))
        self.assertGreaterEqual(int(r.getheader("Retry-After")), 1)
        time.sleep(0.55)
        self.assertEqual(c.call("POST", "/api/setup", {})[0], 400)
        for _ in range(5):
            c.call("POST", "/api/setup", {})
        self.assertEqual(c.call("POST", "/api/setup", {})[0], 429)
        c.call("POST", "/mock/set", {"setup": True})
        self.assertEqual(c.call("POST", "/api/setup", ok)[0], 202)

    def test_setup_from_station_interface_is_refused(self):
        c, _ = self.server(setup="first")
        h = dict(H, **{"X-Mock-Iface": "sta"})
        self.assertEqual(c.call("POST", "/api/setup", {}, headers=h)[0], 403)
        self.assertEqual(c.call("GET", "/api/wifi/scan", headers={"X-Mock-Iface": "sta"})[0], 403)
        self.assertFalse(c.call("GET", "/api/hello", headers={"X-Mock-Iface": "sta"})[1]["setup"])

    def test_setup_validation(self):
        c, _ = self.server(setup="first")
        ok = {"ssid": "net", "psk": "wifipassword", "admin_password": "adminpass1"}
        cases = [
            ({k: v for k, v in ok.items() if k != "ssid"}, "invalid", "ssid"),
            ({k: v for k, v in ok.items() if k != "psk"}, "invalid", "psk"),
            ({k: v for k, v in ok.items() if k != "admin_password"}, "invalid", "admin_password"),
            (dict(ok, ssid=""), "invalid", "ssid"), (dict(ok, ssid="x" * 33), "length", "ssid"),
            (dict(ok, psk="short"), "length", "psk"), (dict(ok, hostname="Bad_Name"), "format", "hostname"),
            (dict(ok, psk="a" * 64), "length", "psk"), (dict(ok, psk="caf\u00e9-caf\u00e9"), "format", "psk"),
            (dict(ok, admin_password="short"), "length", "admin_password"),
            (dict(ok, admin_password="abc\tdefgh"), "format", "admin_password"),
            (dict(ok, ssid=5), "invalid", "ssid"),
        ]
        for body, code, field in cases:
            with self.subTest(body=body):
                c.call("POST", "/mock/set", {"setup": True})  # the button: fresh rate limit
                s, js, _, _ = c.call("POST", "/api/setup", body)
                self.assertEqual((s, js["error"], js["field"]), (400, code, field))
        self.assertTrue(c.call("GET", "/api/hello")[1]["setup"])

    def test_button_setup_keeps_existing_admin_password(self):
        c, _ = self.server(setup="button")
        body = {"ssid": "net", "psk": "wifipassword", "admin_password": "adminpass1"}
        s, js, _, _ = c.call("POST", "/api/setup", body)
        self.assertEqual((s, js["error"], js["field"]), (400, "cross", "admin_password"))
        del body["admin_password"]
        self.assertEqual(c.call("POST", "/api/setup", body)[0], 202)
        time.sleep(0.4)
        self.assertEqual(c.login(PW)[0], 204)

    def test_captive_redirect_only_in_setup_ap(self):
        c, _ = self.server(setup="first")
        s, _, r, _ = c.call("GET", "/generate_204", headers={})
        self.assertEqual((s, r.getheader("Location")), (302, "http://192.168.4.1/"))
        c2, _ = self.server()
        s, _, r, raw = c2.call("GET", "/some/spa/route", headers={})
        self.assertEqual(s, 200)
        self.assertIn(b"gzip", (r.getheader("Content-Encoding") or "").encode())


class Static(Base):
    def test_index_is_gzip_with_etag_and_csp(self):
        c, _ = self.server()
        s, _, r, raw = c.call("GET", "/", headers={})
        self.assertEqual(s, 200)
        self.assertEqual(r.getheader("Content-Encoding"), "gzip")
        self.assertEqual(r.getheader("Cache-Control"), "no-cache")
        self.assertIn(b"<html lang=", gzip.decompress(raw))
        csp = r.getheader("Content-Security-Policy")
        self.assertIn("script-src 'self'", csp)
        self.assertNotIn("unsafe-inline", csp)
        etag = r.getheader("ETag")
        s, _, r2, raw2 = c.call("GET", "/", headers={"If-None-Match": etag})
        self.assertEqual((s, raw2), (304, b""))

    def test_assets_and_missing_asset(self):
        c, _ = self.server()
        s, _, r, _ = c.call("GET", "/assets/app.js", headers={})
        self.assertEqual(s, 200)
        self.assertIn("javascript", r.getheader("Content-Type"))
        self.assertEqual(c.call("GET", "/assets/nope.js", headers={})[0], 404)

    def test_api_responses_are_no_store(self):
        c, _ = self.server()
        _, _, r, _ = c.call("GET", "/api/hello")
        self.assertEqual(r.getheader("Cache-Control"), "no-store")

    def test_every_document_reply_carries_the_security_headers(self):
        c, _ = self.server()
        s, _, r, _ = c.call("GET", "/", headers={})
        etag = r.getheader("ETag")
        s304, _, r304, _ = c.call("GET", "/", headers={"If-None-Match": etag})
        self.assertEqual(s304, 304)
        spa = c.call("GET", "/some/spa/route", headers={})[2]
        asset = c.call("GET", "/assets/app.js", headers={})[2]
        for reply in (r, r304, spa, asset):
            self.assertEqual(reply.getheader("Content-Security-Policy"), mock_server.CSP)
            self.assertEqual(reply.getheader("X-Frame-Options"), "DENY")
            self.assertEqual(reply.getheader("Referrer-Policy"), "no-referrer")
            self.assertEqual(reply.getheader("X-Content-Type-Options"), "nosniff")

    def test_csp_is_the_one_the_firmware_sends(self):
        header = (REPO / "e4x-modules/components/api/include/e4m/api/http_glue.hpp").read_text(encoding="utf-8")
        m = re.search(r"kContentSecurityPolicy =\s*((?:\s*\"[^\"]*\")+);", header)
        self.assertIsNotNone(m)
        self.assertEqual("".join(re.findall(r'"([^"]*)"', m.group(1))), mock_server.CSP)
        for name, value in mock_server.DOCUMENT_HEADERS:
            if name != "Content-Security-Policy":
                self.assertIn('{"%s", "%s"}' % (name, value), header)

    def test_api_replies_have_nosniff_and_no_store(self):
        c, _ = self.server()
        _, _, r, _ = c.call("GET", "/api/hello")
        self.assertEqual(r.getheader("X-Content-Type-Options"), "nosniff")
        self.assertEqual(r.getheader("Cache-Control"), "no-store")
        self.assertIsNone(r.getheader("Content-Security-Policy"))


class Ota(Base):
    def image(self, n=20000, magic=0xE9):
        return bytes([magic]) + bytes(range(256)) * (n // 256)

    def post(self, c, data, headers=None):
        h = {"X-E4M": "1", "Content-Type": "application/octet-stream"}
        h.update(headers or {})
        return c.call("POST", "/api/ota", headers=dict(h, Cookie=c.cookie), raw=data, auth=False)

    def test_good_image_reports_progress_and_reboots_with_new_version(self):
        c, dev = self.authed()
        sse = Sse(c.port, c.cookie)
        self.addCleanup(sse.close)
        sse.wait("state")
        s, js, _, _ = self.post(c, self.image())
        self.assertEqual(s, 202)
        sse.wait("ota", lambda d: d["state"] == "receiving")
        sse.wait("ota", lambda d: d["state"] == "verifying")
        self.assertEqual(sse.wait("ota", lambda d: d["state"] == "done")["percent"], 100)
        # `done` is never lost to the restart: the `reboot` frame comes after it.
        self.assertEqual(sse.wait("reboot"), {})
        self.assertTrue(sse.closed.wait(3))
        time.sleep(0.3)
        self.assertEqual(dev.fw, "1.0.1")

    def test_same_version_after_rollback_flag(self):
        c, dev = self.authed(ota_result="same")
        self.assertEqual(self.post(c, self.image())[0], 202)
        time.sleep(0.3)
        self.assertEqual(dev.fw, "1.0.0")

    def test_rejections(self):
        c, _ = self.authed()
        s, js, _, _ = self.post(c, self.image(magic=0x00))
        self.assertEqual((s, js["error"], js["field"]), (400, "image", "magic"))
        s, js, _, _ = self.post(c, b"\xe9" * 10)
        self.assertEqual((s, js["error"], js["field"]), (400, "image", "size"))
        s, js, _, _ = self.post(c, self.image(), {"Content-Type": "application/json"})
        self.assertEqual((s, js["error"]), (400, "format"))
        s, js, _, _ = self.post(c, self.image(), {"X-E4M": "0"})
        self.assertEqual((s, js["error"]), (403, "csrf"))

    def test_too_large_and_verify_failure(self):
        c, _ = self.authed(ota_max=10000)
        s, js, _, _ = self.post(c, self.image(20000))
        self.assertEqual((s, js["error"]), (413, "too_large"))
        c2, _ = self.authed(ota_fail="verify")
        s, js, _, _ = self.post(c2, self.image())
        self.assertEqual((s, js["error"], js["field"]), (400, "image", "verify"))


if __name__ == "__main__":
    unittest.main()
