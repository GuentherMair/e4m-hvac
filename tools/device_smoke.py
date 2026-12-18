#!/usr/bin/env python3
"""Smoke checks for a flashed device: docs/spec/testing.md, "Device smoke checklist".

    python3 tools/device_smoke.py --url http://hvac-a1b2c3.local --password SECRET
    python3 tools/device_smoke.py --url http://192.168.1.20 --password SECRET --broker 192.168.1.5
    python3 tools/device_smoke.py --url http://192.168.4.1 --ap-mode      # on the setup AP

Output is TAP (one "ok" / "not ok" line per check, details after '#'); --json
prints one JSON report instead. Exit status 1 when any check fails.
Standard library only, MQTT included (a minimal 3.1.1 client at the bottom).
Checks that cannot run (no password, no broker) are reported as skipped.

Secrets stay off the command line (visible in `ps`): when a flag is absent the
environment is read, E4M_ADMIN_PASSWORD for --password, E4M_BROKER_USER for
--broker-user and E4M_BROKER_PASSWORD for --broker-password.

Nothing here reboots, resets, changes a password or sends a command to a live
heat pump: the HVAC check runs only while the unit link is down (or with
--hvac-write), the OTA checks send images that must be rejected.
"""
import argparse
import http.client
import json
import os
import pathlib
import queue
import re
import secrets
import socket
import ssl
import struct
import sys
import threading
import time
import urllib.parse

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]
                       / "e4x-modules/tools"))

import partition_table  # noqa: E402

# docs/spec/security.md "Network exposure" and rest-api.md; the same value is
# kContentSecurityPolicy in
# e4x-modules/components/api/include/e4m/api/http_glue.hpp.
EXPECTED_CSP = ("default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
                "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'")
DOCUMENT_HEADERS = (("Content-Security-Policy", EXPECTED_CSP), ("X-Frame-Options", "DENY"),
                    ("Referrer-Policy", "no-referrer"), ("X-Content-Type-Options", "nosniff"))
SESSION_GET = ("/api/state", "/api/events", "/api/config/net", "/api/config/mqtt", "/api/config/mqtt/ca",
               "/api/config/unit", "/api/config/env", "/api/log")
SESSION_WRITE = (("POST", "/api/logout"), ("POST", "/api/hvac"), ("POST", "/api/hvac/remote_temp"),
                 ("PUT", "/api/config/net"), ("PUT", "/api/config/mqtt"), ("PUT", "/api/config/mqtt/ca"),
                 ("PUT", "/api/config/unit"), ("PUT", "/api/config/env"), ("PUT", "/api/auth/password"), ("PUT", "/api/debug"),
                 ("POST", "/api/ota"), ("POST", "/api/reboot"), ("POST", "/api/factory-reset"))
STATE_KEYS = {"hvac": {"link", "stale"}, "limits": {"min", "max", "step", "heat", "extended", "display_f"},
              "env": {"present"}, "net": {"mqtt", "ap"}, "sys": {"fw", "uptime_s", "heap_free", "setup", "ota"}}
MAX_BODY = 4096
PUBLIC_MAX_BODY = 1536  # login and setup, no session: rest-api.md "Time limits"
OTA_SLOT_BYTES = partition_table.smallest_app_slot(partition_table.load())
MQTT_CMD_ID_BASE = 0x80000000  # kMqttCmdIdBase: MQTT command ids live above it
CMD_ERRORS = {"json", "invalid", "range", "unsupported", "link", "timeout", "mismatch", "busy"}


class Failure(Exception):
    pass


class Skip(Exception):
    pass


def expect(cond, message):
    if not cond:
        raise Failure(message)


# ---- HTTP ---------------------------------------------------------------------------------

class Resp:
    def __init__(self, status, headers, body):
        self.status, self.headers, self.body = status, headers, body

    def header(self, name):
        return self.headers.get(name.lower())

    @property
    def json(self):
        try:
            return json.loads(self.body)
        except ValueError:
            raise Failure(f"HTTP {self.status}: body is not JSON: {self.body[:80]!r}") from None

    @property
    def error(self):
        try:
            return json.loads(self.body).get("error")
        except (ValueError, AttributeError):
            return None


class Http:
    def __init__(self, url, timeout):
        u = urllib.parse.urlsplit(url if "//" in url else "http://" + url)
        if u.scheme != "http" or not u.hostname:
            raise SystemExit("--url must be http://host[:port]")
        self.host, self.port, self.timeout = u.hostname, u.port or 80, timeout

    def call(self, method, path, body=None, headers=None, cookie=None, raw=None):
        h = {"Accept": "*/*"}
        if method not in ("GET", "HEAD"):
            h["X-E4M"] = "1"
            h["Content-Type"] = "application/json"
        h.update(headers or {})
        h = {k: v for k, v in h.items() if v is not None}
        if cookie:
            h["Cookie"] = cookie
        data = raw if raw is not None else (None if body is None else json.dumps(body).encode())
        c = http.client.HTTPConnection(self.host, self.port, timeout=self.timeout)
        try:
            c.request(method, path, body=data, headers=h)
            r = c.getresponse()
            return Resp(r.status, {k.lower(): v for k, v in r.getheaders()}, r.read())
        finally:
            c.close()

    def socket(self, timeout=None):
        return socket.create_connection((self.host, self.port), timeout=timeout or self.timeout)


class ChunkedDecoder:
    """Incremental Transfer-Encoding: chunked (the firmware streams SSE this way)."""

    def __init__(self):
        self.buf, self.left, self.done = b"", None, False

    def feed(self, data):
        self.buf += data
        out = b""
        while not self.done:
            if self.left is None:
                i = self.buf.find(b"\r\n")
                if i < 0:
                    break
                self.left = int(self.buf[:i].split(b";")[0] or b"0", 16)
                self.buf = self.buf[i + 2:]
                if self.left == 0:
                    self.done = True
                    break
            if len(self.buf) < self.left + 2:
                take = min(len(self.buf), self.left)
                out += self.buf[:take]
                self.buf, self.left = self.buf[take:], self.left - take
                if self.left > 0 or len(self.buf) < 2:
                    break
            else:
                out += self.buf[:self.left]
                self.buf, self.left = self.buf[self.left + 2:], None
                continue
            if self.left == 0:
                self.buf, self.left = self.buf[2:], None
        return out


class SseStream:
    """GET /api/events on its own socket; events arrive on a queue."""

    def __init__(self, http_, cookie):
        self.q = queue.Queue()
        self.closed = threading.Event()
        self.status, self.headers, self.preamble = 0, {}, False
        self.sock = http_.socket()
        self.sock.sendall(("GET /api/events HTTP/1.1\r\nHost: %s\r\nCookie: %s\r\nAccept: text/event-stream\r\n"
                           "Connection: keep-alive\r\n\r\n" % (http_.host, cookie)).encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise Failure("stream closed before the response head")
            head += chunk
        head, _, rest = head.partition(b"\r\n\r\n")
        lines = head.decode("latin-1").split("\r\n")
        self.status = int(lines[0].split()[1])
        self.headers = {k.lower(): v.strip() for k, _, v in (ln.partition(":") for ln in lines[1:])}
        self.decoder = ChunkedDecoder() if "chunked" in self.headers.get("transfer-encoding", "") else None
        self.text = ""
        threading.Thread(target=self.pump, args=(rest,), daemon=True).start()

    def pump(self, first):
        data = first
        try:
            while True:
                if data:
                    self.text += (self.decoder.feed(data) if self.decoder else data).decode("utf-8", "replace")
                    self.parse()
                    if self.decoder and self.decoder.done:
                        break
                data = self.sock.recv(4096)
                if not data:
                    break
        except OSError:
            pass
        self.closed.set()

    def parse(self):
        while "\n\n" in self.text:
            block, self.text = self.text.split("\n\n", 1)
            name, payload = "message", []
            for line in block.split("\n"):
                if line.startswith("event:"):
                    name = line[6:].strip()
                elif line.startswith("data:"):
                    payload.append(line[5:].strip())
                elif line.startswith("retry:"):
                    name, payload = "retry", [line[6:].strip()]
            if payload or name == "retry":
                data = "\n".join(payload)
                try:
                    data = json.loads(data)
                except ValueError:
                    pass
                self.q.put((name, data))

    def wait(self, name, pred=lambda d: True, timeout=5.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                n, d = self.q.get(timeout=max(0.01, end - time.monotonic()))
            except queue.Empty:
                break
            if n == name and pred(d):
                return d
        raise Failure(f"no '{name}' event within {timeout:g} s")

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


# ---- the checks ------------------------------------------------------------------------------

class Smoke:
    def __init__(self, args):
        self.a = args
        self.http = Http(args.url, args.timeout)
        self.hello = None
        self.cookie = None
        self.state = None
        self.mqtt_cfg = None
        self.sse = None
        self.login_tried = False

    # -- helpers
    def get_hello(self):
        if self.hello is None:
            self.hello = self.http.call("GET", "/api/hello").json
        return self.hello

    def need_session(self):
        # Checks may run alone (--only): log in on demand, once.
        if not self.cookie and self.a.password and not self.login_tried:
            self.login_tried = True
            r, cookie = self.login()
            if r.status == 204 and cookie:
                self.cookie = cookie
        if not self.cookie:
            raise Skip("no session (--password missing or login failed)")

    def login(self, password=None):
        r = self.http.call("POST", "/api/login", {"password": password or self.a.password})
        return r, (r.header("set-cookie") or "").split(";")[0]

    def hello_ok(self, within=None):
        t = time.monotonic()
        r = self.http.call("GET", "/api/hello")
        dt = time.monotonic() - t
        expect(r.status == 200, f"GET /api/hello answered {r.status}")
        if within is not None:
            expect(dt <= within, f"GET /api/hello took {dt:.2f} s (limit {within:g} s)")
        return dt

    # -- unauthenticated surface
    def check_hello(self):
        r = self.http.call("GET", "/api/hello")
        expect(r.status == 200, f"status {r.status}")
        js = r.json
        need = {"name", "fw", "setup", "auth_required", "admin_set", "lang"}
        expect(need <= set(js), f"missing keys {sorted(need - set(js))}")
        expect(isinstance(js["name"], str) and isinstance(js["fw"], str) and isinstance(js["lang"], str),
               "name, fw and lang must be strings")
        expect(all(isinstance(js[k], bool) for k in need - {"name", "fw", "lang"}), "flags must be booleans")
        expect(js["auth_required"] is True, "an anonymous caller must see auth_required")
        if self.a.ap_mode:
            expect(js["setup"] is True, "--ap-mode: hello.setup must be true on the setup AP")
        self.hello = js
        return f"{js['name']} fw {js['fw']} setup={js['setup']} admin_set={js['admin_set']}"

    def check_document_headers(self):
        r = self.http.call("GET", "/", headers={"Accept": "text/html"})
        expect(r.status == 200, f"GET / answered {r.status}")
        expect(r.header("content-encoding") == "gzip", "the UI must be served gzip")
        expect(r.header("etag"), "no ETag")
        expect(r.header("cache-control") == "no-cache", f"Cache-Control: {r.header('cache-control')}")
        for name, value in DOCUMENT_HEADERS:
            expect(r.header(name) == value, f"{name}: {r.header(name)!r}, want {value!r}")
        r2 = self.http.call("GET", "/", headers={"If-None-Match": r.header("etag")})
        expect(r2.status == 304 and r2.body == b"", f"conditional GET answered {r2.status}")
        for name, value in DOCUMENT_HEADERS:
            expect(r2.header(name) == value, f"304 lacks {name}")
        return "CSP, X-Frame-Options, Referrer-Policy, nosniff, gzip, ETag, 304"

    def check_api_headers(self):
        r = self.http.call("GET", "/api/hello")
        expect(r.header("x-content-type-options") == "nosniff", "API reply without nosniff")
        expect(r.header("cache-control") == "no-store", f"Cache-Control: {r.header('cache-control')}")
        expect("application/json" in (r.header("content-type") or ""), "API reply is not JSON")

    def check_unauthenticated_401(self):
        for path in SESSION_GET:
            r = self.http.call("GET", path)
            expect(r.status == 401 and r.error == "auth", f"GET {path}: {r.status} {r.error}")
        for method, path in SESSION_WRITE:
            r = self.http.call(method, path, {})
            expect(r.status == 401 and r.error == "auth", f"{method} {path}: {r.status} {r.error}")
        return f"{len(SESSION_GET) + len(SESSION_WRITE)} protected routes"

    def check_unknown_and_method(self):
        r = self.http.call("GET", "/api/no-such-route")
        expect(r.status == 404 and r.error == "not_found", f"unknown API path: {r.status} {r.error}")
        r = self.http.call("PUT", "/api/hello", {})
        expect(r.status == 405 and r.header("allow"), f"wrong method: {r.status}, Allow {r.header('allow')}")
        if not self.a.ap_mode:
            r = self.http.call("GET", "/some/spa/route", headers={"Accept": "text/html"})
            expect(r.status == 200 and r.header("content-encoding") == "gzip", f"SPA fallback: {r.status}")

    # -- login, session
    def check_login_wrong_password(self):
        if not self.get_hello()["admin_set"]:
            raise Skip("no admin password yet (first boot)")
        r, cookie = self.login("wrong-" + secrets.token_hex(4))
        expect(r.status == 401 and r.error == "auth" and not cookie, f"wrong password: {r.status} {r.error}")

    def check_login(self):
        if not self.a.password:
            raise Skip("no --password")
        r, cookie = self.login()
        expect(r.status == 204, f"login answered {r.status} {r.error}")
        sc = r.header("set-cookie") or ""
        expect(re.fullmatch(r"sid=[0-9a-f]{32}", cookie), f"cookie {cookie!r} is not sid=<32 hex>")
        for attr in ("HttpOnly", "SameSite=Strict", "Path=/"):
            expect(attr in sc, f"Set-Cookie lacks {attr}")
        expect(r.body == b"", "login must not return a body")
        self.cookie = cookie
        self.login_tried = True

    def check_csrf_and_content_type(self):
        self.need_session()
        for method, path in (("POST", "/api/logout"), ("PUT", "/api/debug"), ("POST", "/api/hvac")):
            r = self.http.call(method, path, {}, headers={"X-E4M": None}, cookie=self.cookie)
            expect(r.status == 403 and r.error == "csrf", f"{method} {path} without X-E4M: {r.status} {r.error}")
        r = self.http.call("PUT", "/api/debug", raw=b"{}", headers={"Content-Type": "text/plain"}, cookie=self.cookie)
        expect(r.status == 400 and r.error == "json", f"wrong content type: {r.status} {r.error}")
        r = self.http.call("PUT", "/api/debug", raw=b"{", cookie=self.cookie)
        expect(r.status == 400 and r.error == "json", f"malformed JSON: {r.status} {r.error}")
        r = self.http.call("POST", "/api/hvac", {"power": "maybe"}, cookie=self.cookie)
        expect(r.status == 400 and r.error == "invalid", f"unknown token: {r.status} {r.error}")

    def check_state_shape(self):
        self.need_session()
        r = self.http.call("GET", "/api/state", cookie=self.cookie)
        expect(r.status == 200, f"status {r.status}")
        js = r.json
        for group, keys in STATE_KEYS.items():
            expect(isinstance(js.get(group), dict), f"state.{group} missing")
            expect(keys <= set(js[group]) or group == "env" and js[group] == {"present": False}
                   or group == "env" and keys <= set(js[group]),
                   f"state.{group} lacks {sorted(keys - set(js[group]))}")
        expect(js["sys"]["fw"] == self.get_hello()["fw"], "state.sys.fw differs from hello.fw")
        expect(js["sys"]["ota"] in ("idle", "failed"), f"sys.ota {js['sys']['ota']!r} before any upload")
        self.state = js
        return f"hvac.link={js['hvac']['link']} env.present={js['env']['present']} heap_free={js['sys']['heap_free']}"

    # -- limits
    def check_body_limits(self):
        def pad(n):  # a JSON object of exactly n bytes
            return b'{"pad":"' + b"x" * (n - 10) + b'"}'

        r = self.http.call("POST", "/api/login", raw=pad(PUBLIC_MAX_BODY + 1))
        expect(r.status == 413 and r.error == "too_large",
               f"{PUBLIC_MAX_BODY + 1} bytes to login: {r.status} {r.error}")
        self.hello_ok()
        # Read and parsed (no password in it, so nothing counts as an attempt).
        r = self.http.call("POST", "/api/login", raw=pad(PUBLIC_MAX_BODY))
        expect((r.status, r.error) in ((400, "invalid"), (429, "locked")),
               f"a login body of exactly {PUBLIC_MAX_BODY} bytes: {r.status} {r.error}")
        if self.cookie:
            body = pad(MAX_BODY)
            expect(len(body) == MAX_BODY, "test body size")
            r = self.http.call("PUT", "/api/debug", raw=body, cookie=self.cookie)
            expect(r.status == 200, f"a body of exactly {MAX_BODY} bytes was refused: {r.status} {r.error}")
            r = self.http.call("PUT", "/api/debug", raw=pad(MAX_BODY + 1), cookie=self.cookie)
            expect(r.status == 413 and r.error == "too_large", f"{MAX_BODY + 1} bytes: {r.status} {r.error}")
            self.hello_ok()
        return f"{MAX_BODY} with a session, {PUBLIC_MAX_BODY} for login; one more byte is refused"

    def request_head(self, method, path, length, cookie=None, x_e4m=True):
        extra = ("X-E4M: 1\r\n" if x_e4m else "") + (f"Cookie: {cookie}\r\n" if cookie else "")
        return (f"{method} {path} HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\n"
                f"{extra}Content-Length: {length}\r\n\r\n").encode()

    def check_refused_before_the_body(self):
        # No body is sent: neither the answer nor the next client may wait.
        cases = (("PUT", "/api/debug", MAX_BODY, True, 401), ("POST", "/api/login", 100, False, 403),
                 ("POST", "/api/login", PUBLIC_MAX_BODY + 1, True, 413))
        for method, path, length, x_e4m, want in cases:
            s = self.http.socket(timeout=self.a.refuse_max)
            try:
                s.sendall(self.request_head(method, path, length, x_e4m=x_e4m))
                try:
                    got = s.recv(4096).decode("latin-1")
                except socket.timeout:
                    raise Failure(f"{method} {path}: no {want} within {self.a.refuse_max:g} s "
                                  "while the body was withheld") from None
                line = got.split("\r\n")[0]
                expect(line.startswith(f"HTTP/1.1 {want} "), f"{method} {path}: {line!r}, want {want}")
                self.hello_ok(within=self.a.refuse_max)
            finally:
                s.close()
        return "401, 403 and 413 without a body byte"

    def stalled_post(self, method, path, cookie, serve_max, cut_max):
        """Sends one byte of a 100 byte body: (hello served after, request cut after)."""
        s = self.http.socket()
        try:
            s.sendall(self.request_head(method, path, 100, cookie) + b"{")
            t0 = time.monotonic()
            self.hello_ok(within=serve_max)
            served = time.monotonic() - t0
            s.settimeout(cut_max)
            try:
                data = s.recv(4096)  # a 408 or just EOF
            except socket.timeout:
                raise Failure(f"the stalled {method} {path} was still open after {cut_max:g} s") from None
            except OSError:
                data = b""
            cut = time.monotonic() - t0
            expect(not data.startswith(b"HTTP/1.1 200") and not data.startswith(b"HTTP/1.1 204"),
                   "the stalled request was answered as if complete")
        finally:
            s.close()
        return served, cut

    def check_stalled_body_is_bounded(self):
        served, cut = self.stalled_post("POST", "/api/login", None, self.a.stall_serve_max,
                                        self.a.stall_cut_max)
        expect(cut <= self.a.stall_serve_max,
               f"an anonymous body was awaited for {cut:.2f} s (limit {self.a.stall_serve_max:g} s)")
        out = f"anonymous: hello after {served:.2f} s, cut after {cut:.2f} s"
        if self.cookie:
            served, cut = self.stalled_post("PUT", "/api/debug", self.cookie, self.a.stall_auth_max,
                                            self.a.stall_cut_max)
            out += f"; with a session: {served:.2f} s, {cut:.2f} s"
        return out

    def check_idle_connection_does_not_block(self):
        idle = [self.http.socket() for _ in range(3)]
        try:
            dt = self.hello_ok(within=1.0)
        finally:
            for s in idle:
                s.close()
        return f"hello in {dt:.2f} s with 3 silent connections open"

    def check_header_drip_is_cut(self):
        s = self.http.socket()
        t0 = time.monotonic()
        try:
            s.sendall(b"GET /api/hello HTTP/1.1\r\nHost: x\r\nX-Slow: ")
            s.settimeout(0.1)
            while time.monotonic() - t0 < self.a.stall_cut_max:
                try:
                    s.sendall(b"a")  # one byte per 1.5 s: never idle for the receive timeout
                    gone = False
                except OSError:
                    gone = True
                if not gone:
                    try:
                        gone = s.recv(1) == b"" or True
                    except socket.timeout:
                        gone = False
                    except OSError:
                        gone = True
                if gone:
                    break
                time.sleep(1.4)
            else:
                raise Failure(f"a dripped request head was still held after {self.a.stall_cut_max:g} s")
        finally:
            s.close()
        cut = time.monotonic() - t0
        self.hello_ok(within=1.0)
        return f"dropped after {cut:.1f} s, then hello in under 1 s"

    def check_rejected_upload_is_not_drained(self):
        # No session: the 401 goes out at once; the megabyte behind it must not keep the single httpd
        # task busy for a whole request budget while others wait.
        s = self.http.socket(timeout=self.a.timeout)
        body = b"\x00" * 16384
        stop = threading.Event()

        def push():
            try:
                for _ in range(64):
                    if stop.is_set():
                        break
                    s.sendall(body)
            except OSError:
                pass
        try:
            s.sendall(("POST /api/ota HTTP/1.1\r\nHost: x\r\nX-E4M: 1\r\nContent-Type: application/octet-stream\r\n"
                       "Content-Length: %d\r\n\r\n" % (64 * len(body))).encode())
            threading.Thread(target=push, daemon=True).start()
            head = s.recv(4096).decode("latin-1")
            expect(head.startswith("HTTP/1.1 401"), f"upload without a session: {head.splitlines()[0] if head else 'no answer'}")
            dt = self.hello_ok(within=self.a.drain_max)
        finally:
            stop.set()
            s.close()
        return f"401 at once, hello {dt:.2f} s while the body was still arriving"

    def check_lockout(self):
        self.need_session()
        if self.a.no_lockout:
            raise Skip("--no-lockout")
        # security.md: 5 failures lock this source for 5 s; the global backstop
        # (other hosts) can make that up to 60 s, never more after a success.
        for i in range(5):
            r, _ = self.login("wrong-" + secrets.token_hex(4))
            expect(r.status in (401, 429), f"wrong password {i + 1}: {r.status}")
        r, cookie = self.login()
        expect(r.status == 429 and r.error == "locked", f"5 failures did not lock: {r.status} {r.error}")
        ra = r.header("retry-after")
        expect(ra and ra.isdigit() and 1 <= int(ra) <= 60, f"Retry-After {ra!r} outside 1..60 s")
        expect(not cookie, "a locked login must not set a cookie")
        # Same guard for the password change. The current password is wrong on
        # purpose: nothing changes even if the route were not locked.
        r = self.http.call("PUT", "/api/auth/password", {"current": "wrong-" + secrets.token_hex(4),
                                                         "new": "smoke-" + secrets.token_hex(8)}, cookie=self.cookie)
        expect(r.status == 429 and r.error == "locked", f"password change while locked: {r.status} {r.error}")
        time.sleep(int(ra) + 0.5)
        r, cookie = self.login()
        expect(r.status == 204 and cookie, f"login after the lock expired: {r.status} {r.error}")
        self.cookie = cookie
        return f"locked for {ra} s, password change locked too, restored after the wait"

    # -- SSE
    def check_sse_connect(self):
        self.need_session()
        self.sse = SseStream(self.http, self.cookie)
        expect(self.sse.status == 200, f"GET /api/events answered {self.sse.status}")
        expect("text/event-stream" in self.sse.headers.get("content-type", ""), "not an event stream")
        self.sse.wait("retry")
        state = self.sse.wait("state")
        expect(isinstance(state, dict) and "hvac" in state and "sys" in state, "first state event has no snapshot")

    def check_sse_heartbeat(self):
        if not self.sse:
            raise Skip("no stream")
        t = time.monotonic()
        self.sse.wait("ping", timeout=self.a.ping_timeout)
        return f"ping after {time.monotonic() - t:.1f} s"

    def check_sse_command_result(self):
        if not self.sse:
            raise Skip("no stream")
        st = self.state or self.http.call("GET", "/api/state", cookie=self.cookie).json
        link = st["hvac"]["link"]
        if link and not self.a.hvac_write:
            raise Skip("heat pump linked: not sending a command to a live unit (--hvac-write to allow)")
        body = {"setpoint": st["limits"]["min"]} if not link else {"setpoint": st["hvac"].get("setpoint", st["limits"]["min"])}
        r = self.http.call("POST", "/api/hvac", body, cookie=self.cookie)
        expect(r.status == 202 and isinstance(r.json.get("id"), int), f"POST /api/hvac: {r.status} {r.error}")
        cid = r.json["id"]
        ev = self.sse.wait("cmd", lambda d: d.get("id") == cid, timeout=self.a.cmd_timeout)
        if link:
            expect(ev.get("ok") is True or ev.get("error") in CMD_ERRORS, f"cmd event {ev}")
        else:
            expect(ev.get("ok") is False and ev.get("error") in CMD_ERRORS,
                   f"without a unit the command must fail cleanly, got {ev}")
        return f"cmd {cid}: {'ok' if ev.get('ok') else ev.get('error')}"

    def check_sse_ends_on_logout(self):
        self.need_session()
        r, cookie = self.login()
        expect(r.status == 204 and cookie, f"second login: {r.status}")
        stream = SseStream(self.http, cookie)
        try:
            expect(stream.status == 200, f"stream answered {stream.status}")
            stream.wait("state")
            t = time.monotonic()
            out = self.http.call("POST", "/api/logout", {}, cookie=cookie)
            expect(out.status == 204, f"logout answered {out.status}")
            expect(stream.closed.wait(self.a.logout_close_max),
                   f"the stream of a logged-out session stayed open for {self.a.logout_close_max:g} s")
            dt = time.monotonic() - t
        finally:
            stream.close()
        r = self.http.call("GET", "/api/state", cookie=cookie)
        expect(r.status == 401, f"the old cookie still works: {r.status}")
        return f"stream closed {dt:.2f} s after logout"

    # -- OTA
    def check_ota_rejections(self):
        self.need_session()
        h = {"Content-Type": "application/octet-stream"}
        cases = (("garbage", b"\x00" * 200, h, 400, "image"),
                 ("bad magic, large", b"\x7f" * 5000, h, 400, "image"),
                 ("tiny", b"\xe9" * 8, h, 400, "image"),
                 ("wrong content type", b"\xe9" * 200, {"Content-Type": "application/json"}, 400, "format"))
        for name, body, hdr, status, code in cases:
            r = self.http.call("POST", "/api/ota", raw=body, headers=hdr, cookie=self.cookie)
            expect(r.status == status and r.error == code, f"{name}: {r.status} {r.error}, want {status} {code}")
        # Declared oversize: the answer must come without the whole body being sent. esp_http_server
        # only runs a handler once the first body bytes arrived (else 408 after its 2 s timeout).
        s = self.http.socket()
        try:
            s.sendall(("POST /api/ota HTTP/1.1\r\nHost: x\r\nCookie: %s\r\nX-E4M: 1\r\n"
                       "Content-Type: application/octet-stream\r\nContent-Length: %d\r\n\r\n"
                       % (self.cookie, OTA_SLOT_BYTES + 1)).encode() + b"\x00" * 16)
            s.settimeout(self.a.timeout)
            head = s.recv(4096).decode("latin-1")
        finally:
            s.close()
        expect(head.startswith("HTTP/1.1 413"), f"oversize upload: {head.splitlines()[0] if head else 'no answer'}")
        self.hello_ok(within=2.0)
        st = self.http.call("GET", "/api/state", cookie=self.cookie).json
        expect(st["sys"]["fw"] == self.get_hello()["fw"], "the firmware version changed")
        expect(st["sys"]["ota"] in ("idle", "failed"), f"sys.ota {st['sys']['ota']!r}")
        return f"{len(cases) + 1} bad uploads refused, fw {st['sys']['fw']} still running"

    # -- setup mode (AP)
    def check_ap_scan(self):
        r = self.http.call("GET", "/api/wifi/scan")
        expect(r.status == 200, f"scan without a session on the AP: {r.status} {r.error}")
        js = r.json
        expect(isinstance(js.get("scanning"), bool) and isinstance(js.get("aps"), list), "scan shape")
        expect(len(js["aps"]) <= 20, "more than 20 access points")
        for ap in js["aps"]:
            expect({"ssid", "rssi", "secure"} <= set(ap), f"scan entry {ap}")

    def setup_call(self, *a, **kw):
        r = self.http.call("POST", "/api/setup", *a, **kw)
        if r.status == 429 and r.error == "locked":  # 5 per 60 s, security.md
            raise Skip(f"setup rate limit: retry in {r.header('retry-after')} s")
        return r

    def check_ap_setup_validation(self):
        for body, field in (({}, "ssid"), ({"ssid": "x"}, "psk"), ({"ssid": 5, "psk": "x"}, "ssid")):
            r = self.setup_call(body)
            expect(r.status == 400 and r.json.get("field") == field,
                   f"setup {body}: {r.status} {r.body[:60]!r}, want 400 field {field}")
        r = self.setup_call(raw=b"nonsense")
        expect(r.status == 400 and r.error == "json", f"setup with junk: {r.status} {r.error}")

    def check_ap_captive_redirect(self):
        for path in ("/generate_204", "/hotspot-detect.html", "/connecttest.txt", "/no/such/page"):
            r = self.http.call("GET", path)
            expect(r.status == 302 and r.header("location") == "http://192.168.4.1/",
                   f"GET {path}: {r.status} Location {r.header('location')!r}")

    def check_setup_routes_closed_in_sta(self):
        if self.get_hello()["setup"]:
            raise Skip("device is in setup mode")
        for method, path in (("GET", "/api/wifi/scan"), ("POST", "/api/setup")):
            r = self.http.call(method, path, {} if method == "POST" else None)
            expect(r.status == 403 and r.error == "forbidden", f"{method} {path}: {r.status} {r.error}")

    # -- MQTT
    def mqtt_setup(self):
        self.need_session()
        if not self.a.broker:
            raise Skip("no --broker")
        if self.mqtt_cfg is None:
            cfg = self.http.call("GET", "/api/config/mqtt", cookie=self.cookie).json
            if not cfg.get("host"):
                raise Skip("MQTT is not configured on the device")
            base = cfg["base_topic"].replace("{host}", self.get_hello()["name"])
            self.mqtt_cfg = dict(cfg, base=base)
        return self.mqtt_cfg

    def mqtt_client(self):
        host, _, port = self.a.broker.partition(":")
        port = int(port or (8883 if self.a.broker_ca else 1883))
        c = MqttClient(host, port, "e4m-smoke-" + secrets.token_hex(3), self.a.timeout, self.a.broker_ca)
        c.connect(self.a.broker_user, self.a.broker_password)
        return c

    def check_mqtt_state(self):
        cfg = self.mqtt_setup()
        base, prefix = cfg["base"], cfg["discovery_prefix"]
        c = self.mqtt_client()
        try:
            c.subscribe(base + "/availability", base + "/hvac/state", base + "/sys/state", base + "/hvac/result",
                        prefix + "/climate/+/+/config")
            got = c.collect(self.a.mqtt_timeout, lambda m: {base + "/availability", base + "/hvac/state",
                                                            base + "/sys/state"} <= {t for t, *_ in m})
            by = {}
            for topic, payload, retain in got:
                by.setdefault(topic, (payload, retain))
            expect(base + "/availability" in by, f"no {base}/availability: is the device connected to this broker?")
            expect(by[base + "/availability"][0] == b"online", f"availability {by[base + '/availability'][0]!r}")
            expect(by[base + "/availability"][1], "availability must be retained")
            for suffix in ("hvac/state", "sys/state"):
                expect(base + "/" + suffix in by, f"no {base}/{suffix}")
                expect(by[base + "/" + suffix][1], f"{suffix} must be retained")
            hvac = json.loads(by[base + "/hvac/state"][0])
            expect(isinstance(hvac.get("link"), bool), "hvac/state has no boolean link")
            sysj = json.loads(by[base + "/sys/state"][0])
            expect(sysj.get("fw") == self.get_hello()["fw"], f"sys/state fw {sysj.get('fw')!r} != hello fw")
            expect(isinstance(sysj.get("uptime_s"), int) and isinstance(sysj.get("heap_free"), int), "sys/state shape")
            if cfg.get("discovery"):
                self.discovery = [(t, p) for t, p, _ in got if t.startswith(prefix + "/climate/")]
                if not self.discovery:
                    got2 = c.collect(self.a.mqtt_timeout, lambda m: any(t.startswith(prefix + "/climate/") for t, *_ in m))
                    self.discovery = [(t, p) for t, p, _ in got2 if t.startswith(prefix + "/climate/")]
            else:
                self.discovery = None
        finally:
            c.close()
        return f"availability online, hvac/state link={hvac['link']}, sys/state fw {sysj['fw']}"

    def check_mqtt_discovery(self):
        cfg = self.mqtt_setup()
        if not cfg.get("discovery"):
            raise Skip("discovery is off on the device")
        found = getattr(self, "discovery", None)
        expect(found, f"no retained {cfg['discovery_prefix']}/climate/<node>/<id>/config message")
        topic, payload = found[0]
        doc = json.loads(payload)
        expect(doc.get("~") == cfg["base"], f"discovery '~' is {doc.get('~')!r}, want {cfg['base']!r}")
        expect(isinstance(doc.get("unique_id"), str) and doc["unique_id"], "discovery has no unique_id")
        expect(doc.get("device", {}).get("identifiers"), "discovery has no device identifiers")
        expect(doc.get("availability_topic") == "~/availability" or doc.get("availability"),
               "discovery has no availability")
        return f"{topic} unique_id {doc['unique_id']}"

    def check_mqtt_result(self):
        cfg = self.mqtt_setup()
        base = cfg["base"]
        c = self.mqtt_client()
        try:
            c.subscribe(base + "/hvac/result")
            seen = []
            for payload, want in ((b'{"power":"bogus"}', "invalid"), (b"{not json", "json")):
                c.publish(base + "/hvac/set", payload, qos=1)
                got = c.collect(self.a.mqtt_timeout, lambda m: any(t == base + "/hvac/result" for t, *_ in m))
                res = [json.loads(p) for t, p, _ in got if t == base + "/hvac/result"]
                expect(res, f"no result for {payload!r}")
                r = res[-1]
                expect(r.get("ok") is False and r.get("error") == want, f"result for {payload!r}: {r}")
                expect(isinstance(r.get("id"), int) and r["id"] >= MQTT_CMD_ID_BASE, f"command id {r.get('id')}")
                seen.append(want)
        finally:
            c.close()
        return "rejected: " + ", ".join(seen)

    # -- list
    def checks(self):
        ap = self.a.ap_mode
        session = not ap or bool(self.a.password)
        out = [("hello unauthenticated", self.check_hello),
               ("document headers (CSP, frame, referrer, nosniff)", self.check_document_headers),
               ("api headers (nosniff, no-store)", self.check_api_headers),
               ("protected routes: 401 without a session", self.check_unauthenticated_401),
               ("unknown path, wrong method, SPA fallback", self.check_unknown_and_method)]
        if ap:
            out += [("setup AP: scan without a session", self.check_ap_scan),
                    ("setup AP: setup input validation", self.check_ap_setup_validation),
                    ("setup AP: captive redirects", self.check_ap_captive_redirect)]
        else:
            out += [("setup routes closed outside setup", self.check_setup_routes_closed_in_sta)]
        out += [("login: wrong password", self.check_login_wrong_password)]
        if session:
            out += [("login", self.check_login),
                    ("403 without X-E4M, content type, JSON errors", self.check_csrf_and_content_type),
                    ("state shape", self.check_state_shape)]
        out += [("body limit (4096, login 1536)", self.check_body_limits),
                ("refused before the body", self.check_refused_before_the_body),
                ("silent connections do not block", self.check_idle_connection_does_not_block),
                ("stalled POST is bounded", self.check_stalled_body_is_bounded),
                ("dripped request head is cut", self.check_header_drip_is_cut),
                ("rejected upload body is not drained for long", self.check_rejected_upload_is_not_drained)]
        if session and not ap:
            out += [("lockout is bounded and restores", self.check_lockout),
                    ("sse: connect, retry, state", self.check_sse_connect),
                    ("sse: heartbeat", self.check_sse_heartbeat),
                    ("sse: command result event", self.check_sse_command_result),
                    ("sse: stream ends on logout", self.check_sse_ends_on_logout),
                    ("ota: bad uploads are rejected", self.check_ota_rejections),
                    ("mqtt: availability, hvac/state, sys/state", self.check_mqtt_state),
                    ("mqtt: discovery", self.check_mqtt_discovery),
                    ("mqtt: command results", self.check_mqtt_result)]
        return out

    def run(self, report):
        only = [s for s in (self.a.only or "").split(",") if s]
        skip = [s for s in (self.a.skip or "").split(",") if s]
        for name, fn in self.checks():
            if (only and not any(o in name for o in only)) or any(s in name for s in skip):
                continue
            t = time.monotonic()
            try:
                detail = fn()
                report.add(name, "ok", detail or "", time.monotonic() - t)
            except Skip as e:
                report.add(name, "skip", str(e), time.monotonic() - t)
            except Failure as e:
                report.add(name, "fail", str(e), time.monotonic() - t)
            except (OSError, http.client.HTTPException, ValueError, KeyError) as e:
                report.add(name, "fail", f"{type(e).__name__}: {e}", time.monotonic() - t)
        if self.sse:
            self.sse.close()
        if self.cookie:  # leave no session behind
            try:
                self.http.call("POST", "/api/logout", {}, cookie=self.cookie)
            except (OSError, http.client.HTTPException):
                pass


# ---- reporting -----------------------------------------------------------------------------------

class Report:
    def __init__(self, as_json, out=None, err=None):
        self.as_json, self.out, self.err, self.items = as_json, out or sys.stdout, err or sys.stderr, []

    def add(self, name, status, detail, seconds):
        self.items.append({"name": name, "status": status, "detail": detail, "seconds": round(seconds, 2)})
        n = len(self.items)
        tail = f" # {detail}" if detail else ""
        line = {"ok": f"ok {n} - {name}{tail}", "fail": f"not ok {n} - {name}{tail}",
                "skip": f"ok {n} - {name} # SKIP {detail}"}[status]
        print(line, file=self.err if self.as_json else self.out, flush=True)

    def count(self, status):
        return sum(1 for i in self.items if i["status"] == status)

    def finish(self, url):
        passed, failed, skipped = self.count("ok"), self.count("fail"), self.count("skip")
        if self.as_json:
            print(json.dumps({"url": url, "passed": passed, "failed": failed, "skipped": skipped,
                              "checks": self.items}, indent=1), file=self.out)
        else:
            print(f"1..{len(self.items)}\n# {passed} passed, {failed} failed, {skipped} skipped", file=self.out)
        return 0 if failed == 0 else 1


# ---- minimal MQTT 3.1.1 client -------------------------------------------------------------------------

def _varint(n):
    out = bytearray()
    while True:
        b, n = n & 0x7F, n >> 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def _str(s):
    b = s.encode() if isinstance(s, str) else s
    return struct.pack(">H", len(b)) + b


class MqttClient:
    def __init__(self, host, port, client_id, timeout=5.0, ca=None):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        if ca:  # the same checks as on the device: the CA and the name
            ctx = ssl.create_default_context(cafile=ca)
            self.sock = ctx.wrap_socket(self.sock, server_hostname=host)
        self.client_id, self.pid, self.buf, self.timeout = client_id, 0, b"", timeout
        self.messages = []

    def send(self, first, body=b""):
        self.sock.sendall(bytes([first]) + _varint(len(body)) + body)

    def read_exact(self, n, end):
        while len(self.buf) < n:
            left = end - time.monotonic()
            if left <= 0:
                raise TimeoutError
            self.sock.settimeout(left)
            chunk = self.sock.recv(4096)
            if not chunk:
                raise Failure("the broker closed the connection")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def packet(self, timeout):
        end = time.monotonic() + timeout
        first = self.read_exact(1, end)[0]
        mult, length = 1, 0
        while True:
            b = self.read_exact(1, end)[0]
            length += (b & 0x7F) * mult
            mult *= 128
            if not b & 0x80:
                break
        return first, self.read_exact(length, end)

    def connect(self, user=None, password=None):
        flags = 0x02 | (0x80 if user else 0) | (0x40 if user and password else 0)
        body = _str("MQTT") + bytes([4, flags]) + struct.pack(">H", 30) + _str(self.client_id)
        if user:
            body += _str(user) + (_str(password) if password else b"")
        self.send(0x10, body)
        try:
            first, data = self.packet(self.timeout)
        except TimeoutError:
            raise Failure("no CONNACK from the broker") from None
        expect(first == 0x20 and len(data) == 2, "the broker did not answer with CONNACK")
        expect(data[1] == 0, f"the broker refused the connection (code {data[1]})")

    def subscribe(self, *filters):
        self.pid += 1
        body = struct.pack(">H", self.pid) + b"".join(_str(f) + b"\x00" for f in filters)
        self.send(0x82, body)
        end = time.monotonic() + self.timeout
        while time.monotonic() < end:
            try:
                first, data = self.packet(end - time.monotonic())
            except TimeoutError:
                break
            if first == 0x90:
                expect(all(c != 0x80 for c in data[2:]), "the broker refused a subscription")
                return
            self.handle(first, data)
        raise Failure("no SUBACK from the broker")

    def publish(self, topic, payload, qos=0, retain=False):
        body = _str(topic)
        if qos:
            self.pid += 1
            body += struct.pack(">H", self.pid)
        self.send(0x30 | (qos << 1) | (1 if retain else 0), body + payload)
        if qos:
            end = time.monotonic() + self.timeout
            while time.monotonic() < end:
                first, data = self.packet(end - time.monotonic())
                if first == 0x40:
                    return
                self.handle(first, data)
            raise Failure("no PUBACK from the broker")

    def handle(self, first, data):
        if first >> 4 != 3:
            return
        qos = (first >> 1) & 3
        n = struct.unpack(">H", data[:2])[0]
        topic = data[2:2 + n].decode("utf-8", "replace")
        rest = data[2 + n:]
        if qos:
            self.send(0x40, rest[:2])
            rest = rest[2:]
        self.messages.append((topic, bytes(rest), bool(first & 1)))

    def collect(self, timeout, done=lambda msgs: False):
        """Reads until done(messages) or the timeout; returns everything seen so far."""
        end = time.monotonic() + timeout
        while time.monotonic() < end and not done(self.messages):
            try:
                first, data = self.packet(min(1.0, max(0.05, end - time.monotonic())))
            except TimeoutError:
                continue
            self.handle(first, data)
        out, self.messages = self.messages, []
        return out

    def close(self):
        try:
            self.send(0xE0)
        except OSError:
            pass
        self.sock.close()


# ---- main -----------------------------------------------------------------------------------------------

def parse_args(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], epilog=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--url", required=True, help="http://host[:port] of the device")
    ap.add_argument("--password", help="admin password (session checks are skipped without it)")
    ap.add_argument("--broker", help="host[:port] of the MQTT broker the device uses (enables the MQTT checks)")
    ap.add_argument("--broker-ca", metavar="FILE", help="PEM file of the CA: connect with TLS (port 8883)")
    ap.add_argument("--broker-user")
    ap.add_argument("--broker-password")
    ap.add_argument("--ap-mode", action="store_true", help="the device is in setup mode on its AP: setup checks only")
    ap.add_argument("--json", action="store_true", help="print a JSON report on stdout (progress goes to stderr)")
    ap.add_argument("--only", help="comma separated name fragments: run only these checks")
    ap.add_argument("--skip", help="comma separated name fragments: leave these checks out")
    ap.add_argument("--timeout", type=float, default=8.0, help="seconds per HTTP request")
    ap.add_argument("--ping-timeout", type=float, default=20.0, help="seconds to wait for the SSE ping (15 s apart)")
    ap.add_argument("--cmd-timeout", type=float, default=15.0, help="seconds to wait for the cmd event")
    ap.add_argument("--mqtt-timeout", type=float, default=10.0)
    ap.add_argument("--hvac-write", action="store_true", help="also send a (no-op) command while the unit is linked")
    ap.add_argument("--no-lockout", action="store_true", help="skip the lockout check (about 8 s)")
    ap.add_argument("--stall-serve-max", type=float, default=2.5,
                    help="seconds another client may wait behind a stalled anonymous POST (body deadline 1 s)")
    ap.add_argument("--stall-auth-max", type=float, default=4.5,
                    help="the same behind a stalled request with a session (body deadline 3 s)")
    ap.add_argument("--refuse-max", type=float, default=1.5,
                    help="seconds for a refusal (and the next client) while the body is withheld")
    ap.add_argument("--stall-cut-max", type=float, default=9.0, help="seconds until a stalled request is cut")
    ap.add_argument("--logout-close-max", type=float, default=3.0)
    ap.add_argument("--drain-max", type=float, default=1.5,
                    help="seconds another client may wait while a rejected upload's body is still arriving")
    args = ap.parse_args(argv)
    for name, var in (("password", "E4M_ADMIN_PASSWORD"), ("broker_user", "E4M_BROKER_USER"),
                      ("broker_password", "E4M_BROKER_PASSWORD")):
        if getattr(args, name) is None:
            setattr(args, name, os.environ.get(var) or None)
    return args


def main(argv=None):
    args = parse_args(argv)
    report = Report(args.json)
    smoke = Smoke(args)
    smoke.run(report)
    return report.finish(args.url)


if __name__ == "__main__":
    sys.exit(main())
