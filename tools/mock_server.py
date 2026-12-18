#!/usr/bin/env python3
"""Fake device for exercising the web UI without hardware.

    python3 e4x-modules/tools/build_web.py --lang en --out build/web
    python3 tools/mock_server.py            # prints the admin password

Serves build/web and implements the REST + SSE contract of
docs/spec/rest-api.md with the security rules of docs/spec/security.md.
Standard library only; state lives in memory.
"""
import argparse
import collections
import hashlib
import hmac
import http.server
import json
import math
import pathlib
import random
import re
import secrets
import socket
import socketserver
import sys
import threading
import time
import urllib.parse

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "e4x-modules/tools"))

import partition_table  # noqa: E402
MAX_BODY = 4096
PUBLIC_MAX_BODY = 1536  # firmware: kPublicBodyMaxBytes (login, setup)
# Same value as kContentSecurityPolicy in the shared
# e4x-modules/components/api/include/e4m/api/http_glue.hpp
# (test/web/test_mock_server.py compares the two files).
CSP = ("default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
       "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'")
DOCUMENT_HEADERS = (("Content-Security-Policy", CSP), ("X-Frame-Options", "DENY"),
                    ("Referrer-Policy", "no-referrer"), ("X-Content-Type-Options", "nosniff"))
CAPTIVE_LOCATION = "http://192.168.4.1/"  # Router::kCaptiveLocation
REQUEST_BUDGET = 5.0   # firmware: kRequestBudgetUs
BODY_BUDGET = 3.0      # firmware: kBodyBudgetUs
PUBLIC_BODY_BUDGET = 1.0  # firmware: kPublicBodyBudgetUs
RECV_TIMEOUT = 2.0     # firmware: recv_wait_timeout
OTA_WINDOW = 5.0       # firmware: kOtaWindowUs / kOtaWindowMinBytes
OTA_WINDOW_MIN = 4096
STATUS_TEXT = {200: "OK", 202: "Accepted", 204: "No Content", 302: "Found", 304: "Not Modified",
               400: "Bad Request", 401: "Unauthorized", 403: "Forbidden", 404: "Not Found",
               405: "Method Not Allowed", 409: "Conflict", 413: "Payload Too Large",
               429: "Too Many Requests", 500: "Internal Server Error", 503: "Service Unavailable"}
TOKENS = {
    "power": ["on", "off"],
    "mode": ["auto", "cool", "dry", "fan", "heat"],
    "fan": ["auto", "quiet", "1", "2", "3", "4"],
    "vane": ["auto", "1", "2", "3", "4", "5", "swing"],
    "wide_vane": ["ll", "l", "c", "r", "rr", "split", "swing"],
}
SCAN_APS = [
    {"ssid": "Home-WiFi", "rssi": -48, "secure": True},
    {"ssid": "Neighbour 5G", "rssi": -71, "secure": True},
    {"ssid": "CoffeeShop", "rssi": -83, "secure": False},
    {"ssid": "Home-WiFi", "rssi": -80, "secure": True},
    {"ssid": "Über-Netz", "rssi": -66, "secure": True},
]


class ApiErr(Exception):
    def __init__(self, status, code, field=None, retry=None):
        super().__init__(code)
        self.status, self.code, self.field, self.retry = status, code, field, retry


class Options:
    """Defaults double as the argparse defaults."""
    host = "127.0.0.1"
    port = 8080
    web_dir = str(REPO / "build/web")
    password = None
    setup = None
    auth_fault = False
    no_env = False
    link_down = False
    extended = True
    fail_cmd = "none"
    no_cmd_event = False
    cmd_delay = 0.8
    latency = 0.0
    wander = False
    ping = 15.0
    idle_expiry = 1800.0
    abs_expiry = 43200.0
    lockout_base = 5.0
    lockout_cap = 300.0
    global_lockout_cap = 60.0
    ota_max = partition_table.smallest_app_slot(partition_table.load())
    ota_chunk_delay = 0.004
    ota_result = "ok"
    ota_fail = "none"
    reboot_delay = 1.0
    reboot_time = 4.0
    setup_finish = 3.0
    setup_rate_window = 60.0  # firmware: kSetupRateWindowUs
    scan_time = 1.5
    seed = None
    quiet = False

    def __init__(self, **kw):
        for k, v in kw.items():
            if not hasattr(Options, k):
                raise TypeError(f"unknown option {k}")
            setattr(self, k, v)


# ---- validation helpers ----------------------------------------------------

def hostname_ok(s):
    return bool(re.fullmatch(r"[a-z0-9]([a-z0-9-]*[a-z0-9])?", s)) and len(s) <= 32


def password_problem(s):
    n = len(s.encode("utf-8"))
    if n < 8 or n > 64:
        return "length"
    if re.search(r"[\x00-\x1f\x7f-\x9f]", s):
        return "format"
    return None


def psk_problem(s):
    """settings::check_psk: open, or 8..63 bytes of printable ASCII."""
    if s == "":
        return None
    if not 8 <= len(s.encode("utf-8")) <= 63:
        return "length"
    return None if re.fullmatch(r"[\x20-\x7e]+", s) else "format"


def opt_str(patch, key, max_bytes):
    if key not in patch:
        return None
    v = patch[key]
    if not isinstance(v, str):
        raise ApiErr(400, "invalid", key)
    if len(v.encode("utf-8")) > max_bytes:
        raise ApiErr(400, "length", key)
    return v


def opt_bool(patch, key):
    if key not in patch:
        return None
    if not isinstance(patch[key], bool):
        raise ApiErr(400, "invalid", key)
    return patch[key]


def opt_num(patch, key, lo, hi, whole=True):
    if key not in patch:
        return None
    v = patch[key]
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
        raise ApiErr(400, "invalid", key)
    if whole and v != int(v):
        raise ApiErr(400, "invalid", key)
    if v < lo or v > hi:
        raise ApiErr(400, "range", key)
    return int(v) if whole else v


def topic_problem(s, key, max_bytes):
    if len(s.encode("utf-8")) > max_bytes:
        raise ApiErr(400, "length", key)
    if re.search(r"[+#$]", s) or s.startswith("/") or s.endswith("/"):
        raise ApiErr(400, "format", key)


# ---- outdoor input, season and time zone -----------------------------------

OUT_SOURCES = ("none", "mqtt", "rest")

# The firmware parses the certificate; here its shape is enough.
CA_MAX = 3583
CA_PEM = re.compile(r"(-----BEGIN CERTIFICATE-----[A-Za-z0-9+/=\s]+"
                    r"-----END CERTIFICATE-----\s*)+\Z")
OUTDOOR_C = 4.0  # what the simulated outdoor sensor reports
DST_RULES = ("none", "eu", "us", "au", "nz")
# key: (min, max, default)
OUTDOOR_FIELDS = {
    "out_poll_min": (1, 1440, 10), "out_max_age_min": (0, 1440, 120),
    "wall_factor_pct": (50, 95, 70), "winter_from": (1, 12, 11), "winter_to": (1, 12, 3),
}


def sub_topic_problem(s, key):
    """MQTT filter to subscribe to: no wildcards or `$`, no empty level."""
    if len(s.encode("utf-8")) > 64:
        raise ApiErr(400, "length", key)
    if s and (s[0] == "$" or s[-1] == "/" or "//" in s):
        raise ApiErr(400, "format", key)
    if re.search(r"[+#\x00-\x1f\x7f]", s):
        raise ApiErr(400, "format", key)


def url_problem(s, key):
    if len(s.encode("utf-8")) > 192:
        raise ApiErr(400, "length", key)
    if s and not (re.fullmatch(r"https?://[!-~]+", s) and s.split("://", 1)[1][0] not in "/?#"):
        raise ApiErr(400, "format", key)


def path_ok(p):
    """The grammar of json::find_path: `.key` and `[n]` steps, `.` optional at first."""
    first = True
    while p:
        if p[0] == "[":
            m = re.match(r"\[([0-9]+)\]", p)
            if not m or int(m.group(1)) > 65535:
                return False
            p = p[m.end():]
        else:
            if p[0] == ".":
                p = p[1:]
            elif not first:
                return False
            m = re.match(r"[^\s.\[\]\x00-\x20\x7f-\U0010ffff]+", p)  # printable ASCII
            if not m:
                return False
            p = p[m.end():]
        first = False
    return True


def path_problem(s, key):
    if len(s.encode("utf-8")) > 32:
        raise ApiErr(400, "length", key)
    if not path_ok(s):
        raise ApiErr(400, "format", key)


def opt_token(patch, key, tokens):
    if key not in patch:
        return None
    v = patch[key]
    if not isinstance(v, str) or v.lower() not in tokens:
        raise ApiErr(400, "invalid", key)
    return v.lower()


# ---- demand flags (ventilate / humidify) -----------------------------------

# key: (min, max, default)
DEMAND_FIELDS = {
    "vent_iaq_on": (50, 400, 150), "vent_iaq_off": (25, 350, 100),
    "vent_rh_on": (50, 90, 60), "vent_rh_off": (40, 85, 53),
    "humid_rh_on": (15, 50, 37), "humid_rh_off": (20, 60, 44),
    "demand_dwell_s": (0, 3600, 900),
}
# (off, on, off stays below on); a cross error names `off` if it was sent.
DEMAND_PAIRS = (("vent_iaq_off", "vent_iaq_on", True),
                ("vent_rh_off", "vent_rh_on", True),
                ("humid_rh_off", "humid_rh_on", False))
DEMAND_FLAGS = ("ventilate", "humidify")


def vent_wanted(cur, rh, iaq, c):
    """On at/above an 'on' value, off again once both readings are at/below 'off'."""
    if cur:
        return rh > c["vent_rh_off"] or (iaq is not None and iaq > c["vent_iaq_off"])
    return rh >= c["vent_rh_on"] or (iaq is not None and iaq >= c["vent_iaq_on"])


def humid_wanted(cur, rh, c):
    """On at/below 'on', off again at/above 'off'."""
    return rh < c["humid_rh_off"] if cur else rh <= c["humid_rh_on"]


# ---- login lockout ---------------------------------------------------------

class LoginGuard:
    """e4x-modules/components/auth LoginGuard: per source (8 slots) plus a
    global backstop that counts each source's first five failures only."""
    SLOTS = 8
    THRESHOLD = 5
    GLOBAL_THRESHOLD = 20

    def __init__(self, opts):
        self.o = opts
        self.clear()

    def clear(self):
        self.slots = collections.OrderedDict()  # source -> [failures, locked_until], LRU first
        self.total = [0, 0.0]

    def _count(self, counter, threshold, cap):
        counter[0] += 1
        if counter[0] < threshold:
            return False
        span = min(self.o.lockout_base * 2 ** min(counter[0] - threshold, 30), cap)
        counter[1] = max(counter[1], time.monotonic() + span)
        return True

    def remaining(self, source):
        """Seconds until this source may try: the longer of its two locks."""
        now = time.monotonic()
        own = self.slots.get(source, (0, 0.0))[1]
        return max(0.0, own - now, self.total[1] - now)

    def fail(self, source):
        """(source locked, everyone locked) by this failure."""
        now = time.monotonic()
        if source not in self.slots and len(self.slots) >= self.SLOTS:
            unlocked = [k for k, v in self.slots.items() if v[1] <= now]
            del self.slots[unlocked[0] if unlocked else next(iter(self.slots))]
        slot = self.slots.setdefault(source, [0, 0.0])
        self.slots.move_to_end(source)
        by_source = self._count(slot, self.THRESHOLD, self.o.lockout_cap)
        # One source alone never reaches the backstop: only its first few count.
        everyone = slot[0] <= self.THRESHOLD and self._count(
            self.total, self.GLOBAL_THRESHOLD, self.o.global_lockout_cap)
        return by_source, everyone

    def success(self, source):
        self.slots.pop(source, None)
        self.total = [0, 0.0]


# ---- the fake device -------------------------------------------------------

class Client:
    def __init__(self):
        import queue
        self.q = queue.Queue(maxsize=8)
        self.dead = False
        self.closing = False  # flush the queue, then end the stream


class Device:
    def __init__(self, opts):
        self.o = opts
        self.rng = random.Random(opts.seed)
        self.lock = threading.RLock()
        self.clients = []
        self.timers = set()
        self.stop_flag = threading.Event()
        self.fw = "1.0.0"
        self.cmd_id = 0
        self.flags = {"fail_cmd": opts.fail_cmd, "no_cmd_event": opts.no_cmd_event,
                      "cmd_delay": opts.cmd_delay, "latency": opts.latency,
                      "env_present": not opts.no_env, "hang": "",
                      "ventilate": "auto", "humidify": "auto"}
        self.admin = None
        self.password_plain = None
        # An unreadable stored record: no usable admin, and setup opens only by button.
        self.auth_fault = bool(opts.auth_fault)
        if opts.setup not in ("first", "closed") and not self.auth_fault:
            self.password_plain = opts.password or secrets.token_urlsafe(9)
            self.set_admin(self.password_plain)
        self.setup_active = opts.setup in ("first", "button")
        self.ap_mode = opts.setup is not None
        self.defaults()
        self.boot()

    # state ----------------------------------------------------------------
    def boot(self):
        o = self.o
        self.t0 = time.monotonic()
        self.down_until = 0.0
        self.sessions = collections.OrderedDict()
        self.guard = LoginGuard(o)  # RAM only: a reboot clears it
        self.log_seq = 0
        self.logs = collections.deque(maxlen=200)
        self.ota = {"state": "idle", "percent": 0}
        self.ota_busy = False
        self.setup_tries = collections.deque()
        self.scan_started = -100.0
        self.scan_done = False
        self.hvac = {"power": "on", "mode": "cool", "setpoint": 22.0,
                     "fan": "auto", "vane": "auto", "wide_vane": "c", "isee": False,
                     "room_temp": 23.5, "operating": True, "compressor_hz": 30, "remote_active": False}
        self.link_flag = not o.link_down
        self.env = {"temperature": 22.4, "humidity": 41.2, "pressure": 1008.3, "gas_kohm": 152.3,
                    "iaq": 48.0, "iaq_accuracy": 3}
        self.demand = {k: False for k in DEMAND_FLAGS}
        self.demand_since = {}
        self.net_state = {"ip": "192.168.1.20", "rssi": -58, "mqtt": True}
        self.debug = {"mqtt_log": False, "packets": False, "log_level": "info"}
        self.log("info", "boot")

    def defaults(self):
        self.cfg = {
            "net": {"hostname": "hvac-a1b2c3", "ssid": "Home-WiFi", "psk": "secretsecret",
                    "ntp_server": "pool.ntp.org", "tz_offset_min": 0, "tz_dst": "none",
                    "public_state": False, "clock_12h": False},
            "mqtt": {"host": "mqtt.local", "port": 1883, "tls": False, "user": "", "password": "",
                     "base_topic": "e4m/{host}", "discovery": True,
                     "discovery_prefix": "homeassistant"},
            "unit": {"display_f": False, "min_c": 16, "max_c": 31, "step": 1, "heat_supported": True,
                     "led_enabled": True, "remote_temp_timeout_s": 300},
            "env": {"temp_offset_c": 0.0, "altitude_m": 0,
                    **{k: v[2] for k, v in DEMAND_FIELDS.items()},
                    "out_src": "none", "out_topic": "", "out_url": "", "out_path": ".temperature",
                    **{k: v[2] for k, v in OUTDOOR_FIELDS.items()}, "season_on": False,
                    "interval_s": 30},
        }
        self.ca = ""

    def uptime(self):
        return int(time.monotonic() - self.t0)

    def log(self, level, msg):
        with self.lock:
            self.log_seq += 1
            line = {"n": self.log_seq, "t": int((time.monotonic() - self.t0) * 1000), "l": level, "m": msg}
            self.logs.append(line)
        self.emit("log", line)

    # setup -----------------------------------------------------------------
    def set_setup(self, on):
        """True: the 3 s button hold. False: the setup window ran out."""
        self.setup_active = on
        # An unclaimed device keeps its AP (net_state.cpp reconcile).
        self.ap_mode = on or (self.admin is None and not self.auth_fault)
        if on:
            self.setup_tries.clear()
            self.guard.clear()

    def check_setup_rate(self):
        """At most 5 POST /api/setup per rolling window (api/core/throttle)."""
        with self.lock:
            now, window = time.monotonic(), self.o.setup_rate_window
            while self.setup_tries and now - self.setup_tries[0] >= window:
                self.setup_tries.popleft()
            if len(self.setup_tries) >= 5:
                raise ApiErr(429, "locked", retry=math.ceil(self.setup_tries[0] + window - now))

    def setup_attempt(self):
        with self.lock:
            self.check_setup_rate()
            self.setup_tries.append(time.monotonic())

    # auth ------------------------------------------------------------------
    def set_admin(self, password):
        salt = secrets.token_bytes(16)
        self.admin = (salt, hashlib.pbkdf2_hmac("sha256", password.encode(), salt, 10000))

    def check_password(self, password):
        if self.admin is None:
            return False
        salt, want = self.admin
        got = hashlib.pbkdf2_hmac("sha256", password.encode("utf-8", "replace"), salt, 10000)
        return hmac.compare_digest(got, want)

    def check_lock(self, source):
        wait = self.guard.remaining(source)
        if wait > 0:
            raise ApiErr(429, "locked", retry=math.ceil(wait))

    def failed_check(self, what, source):
        by_source, everyone = self.guard.fail(source)
        locks = (", source and global lock" if by_source and everyone else
                 ", source lock" if by_source else ", global lock" if everyone else "")
        self.log("warn", f"{what} from {source}{locks}")

    def new_session(self):
        tok = secrets.token_hex(16)
        now = time.monotonic()
        self.sessions[tok] = {"created": now, "last": now}
        while len(self.sessions) > 4:
            self.sessions.popitem(last=False)
        return tok

    def session_alive(self, tok):
        """Like valid_session without touching the idle timer (open streams)."""
        with self.lock:
            s = self.sessions.get(tok) if tok else None
            if s is None:
                return False
            now = time.monotonic()
            return now - s["last"] <= self.o.idle_expiry and now - s["created"] <= self.o.abs_expiry

    def valid_session(self, tok):
        if not tok or tok not in self.sessions:
            return False
        s = self.sessions[tok]
        now = time.monotonic()
        if now - s["last"] > self.o.idle_expiry or now - s["created"] > self.o.abs_expiry:
            del self.sessions[tok]
            return False
        s["last"] = now
        self.sessions.move_to_end(tok)
        return True

    # snapshots -------------------------------------------------------------
    def limits(self):
        u = self.cfg["unit"]
        step = u["step"] if self.o.extended else 1
        return {"min": u["min_c"], "max": u["max_c"], "step": step, "heat": u["heat_supported"],
                "extended": bool(self.o.extended), "display_f": bool(u["display_f"])}

    def hvac_json(self):
        h = dict(self.hvac)
        h["link"] = self.link_flag
        h["stale"] = not self.link_flag
        return h

    def env_json(self):
        if not self.flags["env_present"]:
            return {"present": False}
        e = self.env
        t, rh = e["temperature"], e["humidity"]
        es = 6.112 * math.exp(17.62 * t / (243.12 + t))
        g = math.log(rh / 100) + 17.62 * t / (243.12 + t)
        j = {"present": True, "kind": "bme688", "temperature": round(t, 1), "humidity": round(rh, 1),
             "pressure": round(e["pressure"], 1), "dew_point": round(243.12 * g / (17.62 - g), 1),
             "abs_humidity": round(216.7 * (rh / 100 * es) / (273.15 + t), 1),
             "gas_kohm": round(e["gas_kohm"], 1), "iaq": int(round(e["iaq"])),
             "iaq_accuracy": e["iaq_accuracy"],
             "valid": {"climate": True, "iaq": e["iaq_accuracy"] >= 2}}
        for k in DEMAND_FLAGS:
            v = self.demand_value(k)
            if v is not None:
                j[k] = v  # omitted while unknown
        if self.cfg["env"]["out_src"] != "none":
            j["outdoor"] = OUTDOOR_C
        j["vent_rh"] = self.rh_gate(j["dew_point"])
        return j

    def rh_gate(self, dew_point):
        """Why humidity does or does not switch `ventilate`, as the device says."""
        c = self.cfg["env"]
        if c["out_src"] != "none":
            return "active" if OUTDOOR_C < dew_point else "warm"
        if not c["season_on"]:
            return "no_source"
        month = time.gmtime(time.time() + self.cfg["net"]["tz_offset_min"] * 60).tm_mon
        a, b = c["winter_from"], c["winter_to"]
        winter = a <= month <= b if a <= b else month >= a or month <= b
        return "active" if winter else "summer"

    def demand_value(self, key):
        """The simulated flag, or what /mock/set forced (None = unknown)."""
        f = self.flags[key]
        return self.demand[key] if f == "auto" else f

    def demand_step(self, now):
        """One evaluation; a flag flips only after its target held for the dwell."""
        with self.lock:
            if not self.flags["env_present"]:  # sensor lost: start over
                self.demand = {k: False for k in DEMAND_FLAGS}
                self.demand_since.clear()
                return False
            c, e = self.cfg["env"], self.env
            rh = e["humidity"]
            iaq = e["iaq"] if e["iaq_accuracy"] >= 2 else None
            want = {"ventilate": vent_wanted(self.demand["ventilate"], rh, iaq, c),
                    "humidify": humid_wanted(self.demand["humidify"], rh, c)}
            changed = False
            for k, w in want.items():
                if w == self.demand[k]:
                    self.demand_since.pop(k, None)
                elif now - self.demand_since.setdefault(k, now) >= c["demand_dwell_s"]:
                    self.demand[k] = w
                    del self.demand_since[k]
                    changed = True
            return changed

    def net_json(self):
        if self.ap_mode and self.setup_active:
            return {"mqtt": False, "ap": True}
        n = self.net_state
        return {"ip": n["ip"], "rssi": n["rssi"], "mqtt": n["mqtt"], "ap": self.ap_mode}

    def sys_json(self):
        n = self.cfg["net"]
        # Daylight saving is not simulated: the offset is the standard one.
        return {"fw": self.fw, "uptime_s": self.uptime(), "heap_free": 182000 - self.rng.randint(0, 900),
                "setup": self.setup_active, "ota": self.ota["state"],
                "time": {"epoch": int(time.time()), "offset_min": n["tz_offset_min"],
                         "clock_12h": n["clock_12h"]}}

    def state(self):
        return {"hvac": self.hvac_json(), "limits": self.limits(), "env": self.env_json(),
                "net": self.net_json(), "sys": self.sys_json()}

    def public_cfg(self, group):
        c = dict(self.cfg[group])
        if group == "net":
            c["psk_set"] = c.pop("psk") != ""
        elif group == "mqtt":
            c["password_set"] = c.pop("password") != ""
        return c

    # events ----------------------------------------------------------------
    def open_client(self):
        c = Client()
        with self.lock:
            self.clients.append(c)
            while len(self.clients) > 3:
                self.clients.pop(0).dead = True
        return c

    def drop_client(self, c):
        with self.lock:
            if c in self.clients:
                self.clients.remove(c)

    def drop_all_clients(self):
        with self.lock:
            for c in self.clients:
                c.dead = True
            self.clients.clear()

    def announce_reboot(self):
        """Like the firmware: queued frames, a final `reboot` frame, then the streams end."""
        with self.lock:
            self.emit("reboot", {})
            for c in self.clients:
                c.closing = True
            self.clients.clear()

    def emit(self, name, data):
        import queue
        with self.lock:
            for c in list(self.clients):
                try:
                    c.q.put_nowait((name, data))
                except queue.Full:
                    c.dead = True
                    self.clients.remove(c)

    def after(self, delay, fn):
        def run():
            self.timers.discard(t)
            if not self.stop_flag.is_set():
                fn()
        t = threading.Timer(delay, run)
        t.daemon = True
        self.timers.add(t)
        t.start()

    # commands ---------------------------------------------------------------
    def parse_hvac_patch(self, body):
        lim = self.limits()
        patch = {}
        for key, toks in TOKENS.items():
            if key not in body:
                continue
            v = body[key]
            if not isinstance(v, str) or v.lower() not in toks:
                raise ApiErr(400, "invalid", key)
            patch[key] = v.lower()
        if patch.get("mode") == "heat" and not lim["heat"]:
            raise ApiErr(400, "invalid", "mode")
        if "setpoint" in body:
            v = body["setpoint"]
            if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
                raise ApiErr(400, "invalid", "setpoint")
            if v < lim["min"] or v > lim["max"] or round(v / lim["step"]) * lim["step"] != v:
                raise ApiErr(400, "range", "setpoint")
            patch["setpoint"] = float(v)
        if not patch:
            raise ApiErr(400, "invalid")
        return patch

    def post_hvac(self, body):
        patch = self.parse_hvac_patch(body)
        with self.lock:
            self.cmd_id += 1
            cid = self.cmd_id
        self.log("debug", f"cmd {cid} {json.dumps(patch, sort_keys=True)}")
        fail = self.flags["fail_cmd"]

        def finish():
            with self.lock:
                ok = fail == "none" and self.link_flag
                if ok:
                    self.hvac.update(patch)
                    self.hvac["operating"] = self.hvac["power"] == "on"
            if ok:
                self.emit("hvac", self.hvac_json())
            if self.flags["no_cmd_event"]:
                return
            if ok:
                self.emit("cmd", {"id": cid, "ok": True})
            else:
                err = fail if fail != "none" else "link"
                self.emit("cmd", {"id": cid, "ok": False, "error": err})
        self.after(float(self.flags["cmd_delay"]), finish)
        return {"id": cid}

    # reboot / reset ---------------------------------------------------------
    def reboot(self, bump=False, reset=False):
        delay = self.o.reboot_delay
        def go():
            with self.lock:
                if bump:
                    major, minor, patch = (int(x) for x in self.fw.split("."))
                    self.fw = f"{major}.{minor}.{patch + 1}"
                if reset:
                    self.defaults()
                    self.admin = None
                    self.auth_fault = False
                    self.setup_active = self.ap_mode = True
                self.boot()
                self.down_until = time.monotonic() + self.o.reboot_time
            self.drop_all_clients()
        self.announce_reboot()
        self.after(delay, go)

    def is_down(self):
        return time.monotonic() < self.down_until

    # simulation loop --------------------------------------------------------
    def simulate(self):
        n = 0
        while not self.stop_flag.wait(1.0):
            n += 1
            if self.is_down():
                continue
            e = self.env
            if n % 3 == 0:
                e["temperature"] += self.rng.uniform(-0.1, 0.1)
                e["humidity"] = min(80.0, max(20.0, e["humidity"] + self.rng.uniform(-0.4, 0.4)))
                e["pressure"] += self.rng.uniform(-0.2, 0.2)
                e["gas_kohm"] = max(10.0, e["gas_kohm"] + self.rng.uniform(-3, 3))
                e["iaq"] = min(300.0, max(5.0, e["iaq"] + self.rng.uniform(-4, 4)))
                if self.flags["env_present"]:
                    self.emit("env", self.env_json())
            if self.demand_step(time.monotonic()):
                self.emit("env", self.env_json())
            if n % 10 == 0:
                self.net_state["rssi"] = max(-90, min(-40, self.net_state["rssi"] + self.rng.randint(-3, 3)))
                self.emit("net", self.net_json())
            if n % 7 == 0:
                self.log(self.rng.choice(["info", "info", "debug", "warn"]),
                         self.rng.choice(["mqtt: published state", "hvac: poll ok", "net: rssi ok",
                                          "env: reading", "hvac: slow reply"]))
            if self.o.wander and n % 5 == 0:
                with self.lock:
                    self.hvac["room_temp"] = round(self.hvac["room_temp"] + self.rng.choice([-0.5, 0, 0.5]), 1)
                    if n % 25 == 0:
                        self.hvac["mode"] = self.rng.choice(TOKENS["mode"])
                        self.log("info", "hvac: changed by remote control")
                self.emit("hvac", self.hvac_json())

    def ping_loop(self):
        while not self.stop_flag.wait(self.o.ping):
            self.emit("ping", {})

    def start(self):
        for fn in (self.simulate, self.ping_loop):
            threading.Thread(target=fn, daemon=True).start()

    def stop(self):
        self.stop_flag.set()
        for t in list(self.timers):
            t.cancel()
        self.drop_all_clients()


# ---- config groups ---------------------------------------------------------

def apply_net(dev, patch):
    c = dict(dev.cfg["net"])
    v = opt_str(patch, "hostname", 32)
    if v is not None:
        if not hostname_ok(v):
            raise ApiErr(400, "length" if not v else "format", "hostname")
        c["hostname"] = v
    v = opt_str(patch, "ssid", 32)
    if v is not None:
        if "\x00" in v:
            raise ApiErr(400, "format", "ssid")
        c["ssid"] = v
    v = opt_str(patch, "psk", 64)
    if v is not None:
        p = psk_problem(v)
        if p:
            raise ApiErr(400, p, "psk")
        c["psk"] = v
    if opt_bool(patch, "clear_psk"):
        c["psk"] = ""
    v = opt_str(patch, "ntp_server", 64)
    if v is not None:
        c["ntp_server"] = v
    v = opt_num(patch, "tz_offset_min", -720, 840)
    if v is not None:
        if v % 15:
            raise ApiErr(400, "format", "tz_offset_min")
        c["tz_offset_min"] = v
    v = opt_token(patch, "tz_dst", DST_RULES)
    if v is not None:
        c["tz_dst"] = v
    for key in ("public_state", "clock_12h"):
        v = opt_bool(patch, key)
        if v is not None:
            c[key] = v
    return c


def apply_mqtt(dev, patch):
    c = dict(dev.cfg["mqtt"])
    for key, n in (("host", 64), ("user", 64), ("password", 64)):
        v = opt_str(patch, key, n)
        if v is not None:
            c[key] = v
    v = opt_num(patch, "port", 1, 65535)
    if v is not None:
        c["port"] = v
    v = opt_str(patch, "base_topic", 64)
    if v is not None:
        topic_problem(v, "base_topic", 64)
        c["base_topic"] = v
    v = opt_bool(patch, "discovery")
    if v is not None:
        c["discovery"] = v
    v = opt_str(patch, "discovery_prefix", 32)
    if v is not None:
        topic_problem(v, "discovery_prefix", 32)
        c["discovery_prefix"] = v
    v = opt_bool(patch, "tls")
    if v is not None:
        c["tls"] = v
    if opt_bool(patch, "clear_password"):
        c["password"] = ""
    return c


def apply_unit(dev, patch):
    c = dict(dev.cfg["unit"])
    for key in ("display_f", "heat_supported", "led_enabled"):
        v = opt_bool(patch, key)
        if v is not None:
            c[key] = v
    for key, lo, hi in (("min_c", 16, 31), ("max_c", 16, 31), ("remote_temp_timeout_s", 30, 3600)):
        v = opt_num(patch, key, lo, hi)
        if v is not None:
            c[key] = v
    v = opt_num(patch, "step", 0.5, 1, whole=False)
    if v is not None:
        if v not in (0.5, 1):
            raise ApiErr(400, "range", "step")
        c["step"] = int(v) if v == 1 else 0.5
    if c["max_c"] < c["min_c"]:
        raise ApiErr(400, "cross", "max_c")
    return c


def apply_env(dev, patch):
    c = dict(dev.cfg["env"])
    v = opt_num(patch, "temp_offset_c", -10, 10, whole=False)
    if v is not None:
        if abs(v * 10 - round(v * 10)) > 1e-6:
            raise ApiErr(400, "format", "temp_offset_c")
        c["temp_offset_c"] = float(v)
    v = opt_num(patch, "altitude_m", -500, 5000)
    if v is not None:
        c["altitude_m"] = v

    def take(key):
        v = opt_num(patch, key, *DEMAND_FIELDS[key][:2])
        if v is not None:
            c[key] = v

    for off, on, below in DEMAND_PAIRS:
        take(on)
        take(off)
        if not (c[off] < c[on] if below else c[off] > c[on]):
            raise ApiErr(400, "cross", off if off in patch else on)
    take("demand_dwell_s")

    v = opt_token(patch, "out_src", OUT_SOURCES)
    if v is not None:
        c["out_src"] = v
    for key, check in (("out_topic", lambda s: sub_topic_problem(s, "out_topic")),
                       ("out_url", lambda s: url_problem(s, "out_url")),
                       ("out_path", lambda s: path_problem(s, "out_path"))):
        v = opt_str(patch, key, 192)
        if v is not None:
            check(v)
            c[key] = v
    for key, (lo, hi, _) in OUTDOOR_FIELDS.items():
        v = opt_num(patch, key, lo, hi)
        if v is not None:
            c[key] = v
    v = opt_bool(patch, "season_on")
    if v is not None:
        c["season_on"] = v
    v = opt_num(patch, "interval_s", 10, 300)
    if v is not None:
        c["interval_s"] = v
    if c["out_src"] == "mqtt" and not c["out_topic"]:
        raise ApiErr(400, "invalid", "out_topic")
    if c["out_src"] == "rest" and not c["out_url"]:
        raise ApiErr(400, "invalid", "out_url")
    return c


APPLY = {"net": apply_net, "mqtt": apply_mqtt, "unit": apply_unit, "env": apply_env}


# ---- routing ---------------------------------------------------------------

# READ: a session, or anyone on the station side while net.public_state is on.
NONE, SESSION, SETUP, READ = "none", "session", "setup", "read"
JSON_BODY, JSON_OPT, STREAM, NO_BODY = "json", "json?", "stream", "none"


class Request:
    def __init__(self, method, path, query, headers, body, iface, sid, peer=""):
        self.method, self.path, self.query, self.headers = method, path, query, headers
        self.body, self.iface, self.sid, self.peer = body, iface, sid, peer


def build_routes():
    R = {}

    def route(method, path, auth, body):
        def deco(fn):
            R.setdefault(path, {})[method] = (auth, body, fn)
            return fn
        return deco

    @route("GET", "/api/hello", NONE, NO_BODY)
    def hello(dev, req):
        sess = dev.valid_session(req.sid)
        return 200, {"name": dev.cfg["net"]["hostname"], "fw": dev.fw,
                     "setup": dev.setup_active and req.iface == "ap",
                     "auth_required": not sess, "admin_set": dev.admin is not None,
                     "auth_fault": dev.auth_fault, "lang": "en"}

    @route("POST", "/api/login", NONE, JSON_BODY)
    def login(dev, req):
        pw = req.json.get("password")
        if not isinstance(pw, str):
            raise ApiErr(400, "invalid", "password")
        if dev.admin is None:
            raise ApiErr(401, "auth")
        if not dev.check_password(pw):
            dev.failed_check("login failed", req.peer)
            raise ApiErr(401, "auth")
        dev.guard.success(req.peer)
        return 204, None, {"Set-Cookie": f"sid={dev.new_session()}; HttpOnly; SameSite=Strict; Path=/"}

    # Route::gate: refusals known from the head, before the body is read.
    def login_gate(dev, peer):
        dev.check_lock(peer)
    login.gate = login_gate

    @route("POST", "/api/logout", SESSION, JSON_OPT)
    def logout(dev, req):
        dev.sessions.pop(req.sid, None)
        return 204, None, {"Set-Cookie": "sid=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0"}

    @route("GET", "/api/state", READ, NO_BODY)
    def state(dev, req):
        return 200, dev.state()

    @route("POST", "/api/hvac", SESSION, JSON_BODY)
    def hvac(dev, req):
        return 202, dev.post_hvac(req.json)

    @route("POST", "/api/hvac/remote_temp", SESSION, JSON_BODY)
    def remote_temp(dev, req):
        if "temp" not in req.json:
            raise ApiErr(400, "invalid", "temp")
        v = req.json["temp"]
        if v is None:
            dev.hvac["remote_active"] = False
        else:
            if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
                raise ApiErr(400, "invalid", "temp")
            if v < 10 or v > 41:
                raise ApiErr(400, "range", "temp")
            dev.hvac["remote_active"] = True
        dev.emit("hvac", dev.hvac_json())
        return 204, None

    for group in ("net", "mqtt", "unit", "env"):
        def get_cfg(dev, req, group=group):
            return 200, dev.public_cfg(group)

        def put_cfg(dev, req, group=group):
            new = APPLY[group](dev, req.json)
            with dev.lock:
                dev.cfg[group] = new
            dev.log("info", f"config {group} saved")
            if group == "unit":
                dev.emit("state", dev.state())
            return 200, dev.public_cfg(group)
        route("GET", f"/api/config/{group}", SESSION, NO_BODY)(get_cfg)
        route("PUT", f"/api/config/{group}", SESSION, JSON_BODY)(put_cfg)

    def ca_json(dev):
        # `public`: this build also trusts the public certification authorities
        return {"set": dev.ca != "", "bytes": len(dev.ca), "public": True}

    @route("GET", "/api/config/mqtt/ca", SESSION, NO_BODY)
    def get_ca(dev, req):
        return 200, ca_json(dev)

    @route("PUT", "/api/config/mqtt/ca", SESSION, JSON_BODY)
    def put_ca(dev, req):
        pem = req.json.get("pem")
        if not isinstance(pem, str):
            raise ApiErr(400, "invalid", "pem")
        if len(pem) > CA_MAX:
            raise ApiErr(400, "length", "pem")
        if pem and not CA_PEM.match(pem):
            raise ApiErr(400, "format", "pem")
        dev.ca = pem
        dev.log("info", "mqtt ca certificate " + ("stored" if pem else "removed"))
        return 200, ca_json(dev)

    @route("PUT", "/api/auth/password", SESSION, JSON_BODY)
    def password(dev, req):
        cur, new = req.json.get("current"), req.json.get("new")
        for k, v in (("current", cur), ("new", new)):
            if not isinstance(v, str):
                raise ApiErr(400, "invalid", k)
        if not dev.check_password(cur):
            dev.failed_check("password change refused", req.peer)
            raise ApiErr(403, "forbidden", "current")
        dev.guard.success(req.peer)
        p = password_problem(new)
        if p:
            raise ApiErr(400, p, "new")
        dev.set_admin(new)
        for tok in list(dev.sessions):
            if tok != req.sid:
                del dev.sessions[tok]
        dev.log("info", "admin password changed")
        return 204, None

    password.gate = login_gate

    @route("GET", "/api/wifi/scan", SETUP, NO_BODY)
    def scan(dev, req):
        now = time.monotonic()
        with dev.lock:
            if now - dev.scan_started >= 5.0:
                dev.scan_started = now
            scanning = now - dev.scan_started < dev.o.scan_time
            if not scanning:
                dev.scan_done = True
            show = dev.scan_done
        aps = sorted(SCAN_APS, key=lambda a: -a["rssi"])[:20] if show else []
        return 200, {"scanning": scanning, "aps": aps}

    @route("POST", "/api/setup", SETUP, JSON_BODY)
    def setup(dev, req):
        b = req.json
        ssid, psk = b.get("ssid"), b.get("psk")
        for k, v in (("ssid", ssid), ("psk", psk)):
            if not isinstance(v, str):
                raise ApiErr(400, "invalid", k)
        host = b.get("hostname")
        if host is not None and not isinstance(host, str):
            raise ApiErr(400, "invalid", "hostname")
        admin = b.get("admin_password")
        if admin is not None and not isinstance(admin, str):
            raise ApiErr(400, "invalid", "admin_password")
        if dev.admin is None and admin is None:
            raise ApiErr(400, "invalid", "admin_password")
        if dev.admin is not None and admin is not None:
            raise ApiErr(400, "cross", "admin_password")
        if ssid == "":
            raise ApiErr(400, "invalid", "ssid")
        if len(ssid.encode()) > 32 or "\x00" in ssid:
            raise ApiErr(400, "length" if len(ssid.encode()) > 32 else "format", "ssid")
        if host is not None and not hostname_ok(host):
            raise ApiErr(400, "length" if not host or len(host) > 32 else "format", "hostname")
        if psk_problem(psk):
            raise ApiErr(400, psk_problem(psk), "psk")
        if admin is not None and password_problem(admin):
            raise ApiErr(400, password_problem(admin), "admin_password")
        with dev.lock:
            dev.cfg["net"].update(ssid=ssid, psk=psk)
            if host:
                dev.cfg["net"]["hostname"] = host
            if admin is not None:
                dev.set_admin(admin)
                dev.auth_fault = False
        dev.log("info", f"setup accepted from {req.peer}")

        def finish():
            dev.setup_active = dev.ap_mode = False
            dev.emit("net", dev.net_json())
        dev.after(dev.o.setup_finish, finish)
        return 202, {"ok": True}

    setup.gate = lambda dev, peer: dev.check_setup_rate()

    @route("GET", "/api/log", SESSION, NO_BODY)
    def log(dev, req):
        q = urllib.parse.parse_qs(req.query)
        since = 0
        if "since" in q:
            if not re.fullmatch(r"\d{1,10}", q["since"][0]):
                raise ApiErr(400, "format", "since")
            since = int(q["since"][0])
        with dev.lock:
            if since > dev.log_seq:
                since = 0
            lines = [dict(x) for x in dev.logs if x["n"] > since]
            return 200, {"seq": lines[-1]["n"] if lines else dev.log_seq, "lines": lines}

    @route("PUT", "/api/debug", SESSION, JSON_BODY)
    def debug(dev, req):
        b = req.json
        for k in ("mqtt_log", "packets"):
            v = opt_bool(b, k)
            if v is not None:
                dev.debug[k] = v
        if "log_level" in b:
            if not isinstance(b["log_level"], str) or b["log_level"].lower() not in ("error", "warn", "info", "debug"):
                raise ApiErr(400, "invalid", "log_level")
            dev.debug["log_level"] = b["log_level"].lower()
        return 200, dict(dev.debug)

    @route("POST", "/api/reboot", SESSION, JSON_OPT)
    def reboot(dev, req):
        dev.log("info", "reboot requested")
        dev.reboot()
        return 202, {"ok": True}

    @route("POST", "/api/factory-reset", SESSION, JSON_BODY)
    def factory(dev, req):
        if req.json.get("confirm") != "reset":
            raise ApiErr(400, "invalid", "confirm")
        dev.log("warn", "factory reset requested")
        dev.reboot(reset=True)
        return 202, {"ok": True}

    R["/api/events"] = {"GET": (SESSION, NO_BODY, None)}
    R["/api/ota"] = {"POST": (SESSION, STREAM, None)}
    return R


ROUTES = build_routes()


# ---- HTTP handler ----------------------------------------------------------

class BodyTimeout(Exception):
    pass


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "e4m-mock"
    timeout = RECV_TIMEOUT  # one stalled read, like recv_wait_timeout
    dev = None
    web_dir = None
    cache = {"mtime": None, "assets": {}}

    def asset_for(self, path):
        """Assets reload when a new build replaces manifest.json."""
        try:
            m = (pathlib.Path(self.web_dir) / "manifest.json").stat().st_mtime_ns
        except OSError:
            return None
        if self.cache["mtime"] != m:
            self.cache["assets"] = load_assets(self.web_dir)
            self.cache["mtime"] = m
        return self.cache["assets"].get(path)

    def handle_one_request(self):
        """The whole request, headers included, gets REQUEST_BUDGET seconds."""
        self.budget = threading.Timer(REQUEST_BUDGET, self.cut)
        self.budget.daemon = True
        self.budget.start()
        try:
            super().handle_one_request()
        finally:
            self.budget.cancel()

    def cut(self):
        try:
            self.connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def log_message(self, fmt, *args):
        if not self.dev.o.quiet:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    # replies
    def reply(self, status, payload=None, headers=None, close=False):
        close = close or self.unread_body()
        body = b"" if payload is None else json.dumps(payload, separators=(",", ":")).encode()
        self.send_response(status, STATUS_TEXT.get(status))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        if status != 204:
            self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        if status != 204:
            self.send_header("Content-Length", str(len(body)))
        if close:
            self.send_header("Connection", "close")
            self.close_connection = True
        self.end_headers()
        if body and self.command != "HEAD":
            self.wfile.write(body)

    def unread_body(self):
        n = self.headers.get("Content-Length") or ""
        return not self.body_read and n.strip("0") != ""

    def close_if_unread(self):
        if self.unread_body():
            self.send_header("Connection", "close")
            self.close_connection = True

    def error(self, e):
        h = {}
        if e.retry is not None:
            h["Retry-After"] = str(e.retry)
        if e.status == 405:
            h["Allow"] = e.field or ""
        body = {"error": e.code}
        if e.field and e.status != 405:
            body["field"] = e.field
        self.reply(e.status, body, h)

    def iface(self):
        h = self.headers.get("X-Mock-Iface")
        if h in ("ap", "sta"):
            return h
        return "ap" if self.dev.ap_mode else "sta"

    def peer(self):
        """Source address; X-Mock-Source stands in for other hosts."""
        return self.headers.get("X-Mock-Source") or self.client_address[0]

    def sid(self):
        m = re.search(r"(?:^|;\s*)sid=([0-9a-f]{32})", self.headers.get("Cookie", ""))
        return m.group(1) if m else None

    def do_GET(self):
        self.handle_any()

    do_POST = do_PUT = do_DELETE = do_HEAD = do_PATCH = do_GET

    def handle_any(self):
        dev = self.dev
        self.body_read = False
        try:
            if dev.is_down():
                self.close_connection = True
                return
            parsed = urllib.parse.urlsplit(self.path)
            path, query = parsed.path, parsed.query
            if path.startswith("/mock/"):
                self.body_read = True  # mock() consumes its own
                return self.mock(path)
            lat = float(dev.flags["latency"])
            if lat:
                time.sleep(lat)
            if dev.flags["hang"] and path.startswith(dev.flags["hang"]):
                time.sleep(60)
                return
            methods = ROUTES.get(path)
            if methods is None:
                return self.unmatched(path)
            entry = methods.get(self.command)
            if entry is None:
                raise ApiErr(405, "method", ", ".join(sorted(methods)))
            auth, body_mode, fn = entry
            self.authorize(auth)
            req = self.read_request(path, query, body_mode, auth, getattr(fn, "gate", None))
            if path == "/api/events":
                return self.events()
            if path == "/api/ota":
                return self.ota(req)
            out = fn(dev, req)
            status, payload = out[0], out[1]
            self.reply(status, payload, out[2] if len(out) > 2 else None)
        except ApiErr as e:
            self.error(e)
        except BodyTimeout:
            # Like the firmware: httpd's own 408 and the connection goes away.
            self.close_connection = True
            try:
                self.send_response(408, "Request Timeout")
                self.send_header("Connection", "close")
                self.send_header("Content-Length", "0")
                self.end_headers()
            except OSError:
                pass
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    def authorize(self, auth):
        dev = self.dev
        if auth == SESSION and not dev.valid_session(self.sid()):
            raise ApiErr(401, "auth")
        if auth == READ and not dev.valid_session(self.sid()):
            open_read = dev.cfg["net"]["public_state"] and self.command in ("GET", "HEAD")
            if not (open_read and self.iface() == "sta"):
                raise ApiErr(401, "auth")
        if auth == SETUP and not (dev.setup_active and self.iface() == "ap"):
            raise ApiErr(403, "forbidden")
        if self.command not in ("GET", "HEAD") and self.headers.get("X-E4M") != "1":
            raise ApiErr(403, "csrf")

    def read_request(self, path, query, mode, auth, gate):
        """Router::admit first, from the head alone; only then the body."""
        dev = self.dev
        ct = (self.headers.get("Content-Type") or "").split(";")[0].strip().lower()
        raw_len = self.headers.get("Content-Length")
        n = int(raw_len) if raw_len and raw_len.isdigit() else None
        if mode == STREAM:
            if ct != "application/octet-stream":
                raise ApiErr(400, "format")
            req = Request(self.command, path, query, self.headers, None, self.iface(), self.sid())
            req.length = n
            return req
        takes = mode in (JSON_BODY, JSON_OPT)
        public = takes and auth != SESSION
        if n is not None and n > (PUBLIC_MAX_BODY if public else MAX_BODY):
            raise ApiErr(413, "too_large")
        if (raw_len and n is None) or (path == "/api/events" and n):
            raise ApiErr(400, "format")
        if takes and ct != "application/json":
            raise ApiErr(400, "json")
        if gate:
            gate(dev, self.peer())
        data = b""
        if takes and n:
            data = self.read_exact(n, PUBLIC_BODY_BUDGET if public else BODY_BUDGET)
            self.body_read = True
        req = Request(self.command, path, query, self.headers, data, self.iface(), self.sid(), self.peer())
        req.json = {}
        if takes:
            if mode == JSON_BODY and not data:
                raise ApiErr(400, "json")
            if path == "/api/setup":
                dev.setup_attempt()  # counted before parsing, like the firmware
            if data:
                try:
                    req.json = json.loads(data, object_pairs_hook=_unique)
                except ValueError:
                    raise ApiErr(400, "json") from None
                if not isinstance(req.json, dict):
                    raise ApiErr(400, "json")
        return req

    def read_exact(self, n, budget):
        """The body in `budget` seconds in total: a drip does not stretch it."""
        end = time.monotonic() + budget
        buf = b""
        try:
            while len(buf) < n:
                left = end - time.monotonic()
                if left <= 0:
                    raise BodyTimeout
                self.connection.settimeout(left)
                chunk = self.rfile.read1(n - len(buf))
                if not chunk:
                    raise BodyTimeout
                buf += chunk
        except (TimeoutError, OSError):
            raise BodyTimeout from None
        finally:
            try:
                self.connection.settimeout(self.timeout)
            except OSError:
                pass
        return buf

    def unmatched(self, path):
        dev = self.dev
        if path.startswith("/api/"):
            raise ApiErr(404, "not_found")
        if self.command not in ("GET", "HEAD"):
            raise ApiErr(404, "not_found")
        asset = self.asset_for(path)
        if asset is None and self.iface() == "ap":
            self.send_response(302, "Found")
            self.send_header("Location", CAPTIVE_LOCATION)
            self.send_header("Content-Length", "0")
            self.close_if_unread()
            self.end_headers()
            return
        if asset is None:
            if path.startswith("/assets/"):
                raise ApiErr(404, "not_found")
            asset = self.asset_for("/")
        if asset is None:
            raise ApiErr(503, "not_ready")
        self.send_asset(asset)

    def send_asset(self, a):
        if self.headers.get("If-None-Match") == a["etag"]:
            self.send_response(304, "Not Modified")
            self.send_header("ETag", a["etag"])
            for k, v in DOCUMENT_HEADERS:
                self.send_header(k, v)
            self.send_header("Content-Length", "0")
            self.close_if_unread()
            self.end_headers()
            return
        self.send_response(200, "OK")
        self.send_header("Content-Type", a["content_type"])
        self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Length", str(len(a["data"])))
        self.send_header("ETag", a["etag"])
        self.send_header("Cache-Control", "no-cache")
        for k, v in DOCUMENT_HEADERS:
            self.send_header(k, v)
        self.close_if_unread()
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(a["data"])

    # SSE --------------------------------------------------------------------
    def events(self):
        import queue
        dev = self.dev
        self.budget.cancel()  # a stream lives as long as its session
        client = dev.open_client()
        token = self.sid()
        self.close_connection = True
        self.send_response(200, "OK")
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Transfer-Encoding", "chunked")
        self.send_header("Connection", "close")
        self.end_headers()

        def chunk(text):
            data = text.encode()
            self.wfile.write(b"%x\r\n" % len(data) + data + b"\r\n")
            self.wfile.flush()

        def write(name, data):
            chunk(f"event: {name}\ndata: {json.dumps(data, separators=(',', ':'))}\n\n")
        try:
            chunk("retry: 3000\n\n")
            write("state", dev.state())
            idle = 0.0
            while not client.dead and not dev.stop_flag.is_set():
                if client.closing and client.q.empty():
                    break  # everything queued went out, `reboot` last
                if not dev.session_alive(token):
                    break  # logout, password change, expiry, reboot
                try:
                    name, data = client.q.get(timeout=0.2)
                    write(name, data)
                    idle = 0.0
                except queue.Empty:
                    idle += 0.2
                    if idle >= 5:
                        chunk(": keep-alive\n\n")
                        idle = 0.0
            self.wfile.write(b"0\r\n\r\n")
            self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            dev.drop_client(client)

    # OTA --------------------------------------------------------------------
    def ota(self, req):
        dev = self.dev
        self.budget.cancel()  # paced by the minimum rate instead
        n = req.length
        if n is None or n > dev.o.ota_max:
            self.body_read = n is None
            raise ApiErr(413, "too_large")
        with dev.lock:
            if dev.ota_busy:
                raise ApiErr(409, "busy")
            dev.ota_busy = True
        left, last = n, -1
        window_start, window_bytes = time.monotonic(), 0
        try:
            if n < 64:
                raise ApiErr(400, "image", "size")
            self.connection.settimeout(OTA_WINDOW)  # the body may take long, but must move
            first = self.rfile.read(1)
            left -= 1
            if first != b"\xe9":
                raise ApiErr(400, "image", "magic")
            dev.ota = {"state": "receiving", "percent": 0}
            dev.emit("ota", dev.ota)
            while left > 0:
                try:
                    chunk = self.rfile.read1(min(4096, left))
                except OSError:  # TimeoutError is one
                    raise BodyTimeout from None
                if not chunk:
                    raise ApiErr(400, "invalid")
                left -= len(chunk)
                window_bytes += len(chunk)
                now = time.monotonic()
                if now - window_start >= OTA_WINDOW:
                    if window_bytes < OTA_WINDOW_MIN:
                        raise BodyTimeout
                    window_start, window_bytes = now, 0
                pct = int(100 * (n - left) / n)
                if pct != last:
                    last = pct
                    dev.ota = {"state": "receiving", "percent": pct}
                    dev.emit("ota", dev.ota)
                if dev.o.ota_chunk_delay:
                    time.sleep(dev.o.ota_chunk_delay)
            self.body_read = True
            dev.ota = {"state": "verifying", "percent": 100}
            dev.emit("ota", dev.ota)
            time.sleep(0.3)
            if dev.o.ota_fail == "verify":
                raise ApiErr(400, "image", "verify")
            dev.ota = {"state": "done", "percent": 100}
            dev.emit("ota", dev.ota)
            dev.log("info", "firmware accepted, rebooting")
            dev.reboot(bump=dev.o.ota_result == "ok")
            self.reply(202, {"ok": True})
        except BodyTimeout:
            dev.ota = {"state": "failed", "percent": dev.ota["percent"]}
            dev.emit("ota", dev.ota)
            raise
        except ApiErr:
            dev.ota = {"state": "failed", "percent": dev.ota["percent"]}
            dev.emit("ota", dev.ota)
            while left > 0:  # read the rest so the client sees the reply
                left -= len(self.rfile.read(min(65536, left)) or b"\0" * left)
            self.body_read = True
            raise
        finally:
            dev.ota_busy = False
            try:
                self.connection.settimeout(self.timeout)
            except OSError:
                pass

    # mock control -----------------------------------------------------------
    def mock(self, path):
        dev = self.dev
        if path == "/mock/state":
            return self.reply(200, {"flags": dev.flags, "link": dev.link_flag, "setup": dev.setup_active,
                                    "ap": dev.ap_mode,
                                    "sessions": len(dev.sessions), "clients": len(dev.clients)})
        if path != "/mock/set" or self.command != "POST":
            return self.reply(404, {"error": "not_found"})
        n = int(self.headers.get("Content-Length") or 0)
        try:
            b = json.loads(self.rfile.read(n) or b"{}")
        except ValueError:
            return self.reply(400, {"error": "json"})
        for k in DEMAND_FLAGS:  # true, false, null (unknown) or "auto" (simulated)
            if k in b and not (b[k] is None or isinstance(b[k], bool) or b[k] == "auto"):
                return self.reply(400, {"error": "invalid", "field": k})
        for k in ("fail_cmd", "no_cmd_event", "cmd_delay", "latency", "env_present", "hang") + DEMAND_FLAGS:
            if k in b:
                dev.flags[k] = b[k]
        if "link" in b:
            dev.link_flag = bool(b["link"])
            dev.emit("hvac", dev.hvac_json())
        if b.get("drop_sse"):
            dev.drop_all_clients()
        if b.get("expire_sessions"):
            dev.sessions.clear()
        if "down" in b:
            dev.down_until = time.monotonic() + float(b["down"])
            dev.drop_all_clients()
        if "setup" in b:
            dev.set_setup(bool(b["setup"]))
            dev.emit("net", dev.net_json())
        if "env_present" in b or any(k in b for k in DEMAND_FLAGS):
            dev.emit("env", dev.env_json())
        self.reply(200, {"ok": True})


def _unique(pairs):
    out = {}
    for k, v in pairs:
        if k in out:
            raise ValueError("duplicate key")
        out[k] = v
    return out


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def load_assets(web_dir):
    web = pathlib.Path(web_dir)
    try:
        manifest = json.loads((web / "manifest.json").read_text())
    except (OSError, ValueError):
        return {}
    out = {}
    for a in manifest["assets"]:
        out[a["path"]] = {"data": (web / a["file"]).read_bytes(), "etag": a["etag"],
                          "content_type": a["content_type"]}
    return out


def make_server(opts):
    """Returns (httpd, device); the caller starts serving."""
    dev = Device(opts)
    handler = type("BoundHandler", (Handler,), {"dev": dev, "web_dir": opts.web_dir,
                                                "cache": {"mtime": None, "assets": {}}})
    httpd = Server((opts.host, opts.port), handler)
    dev.start()
    return httpd, dev


def parse_args(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    d = Options
    ap.add_argument("--host", default=d.host)
    ap.add_argument("--port", type=int, default=d.port)
    ap.add_argument("--web-dir", default=d.web_dir, help="output of build_web.py")
    ap.add_argument("--lang", help="build the UI in this language into --web-dir first")
    ap.add_argument("--password", help="admin password (default: random, printed)")
    ap.add_argument("--setup", nargs="?", const="first", choices=["first", "button", "closed"],
                    help="start on the AP: 'first' = no admin password yet, 'button' = window opened by\n"
                         "the button, 'closed' = no admin password and the window is over")
    ap.add_argument("--auth-fault", action="store_true",
                    help="the stored admin record is unusable: no login, setup only by button")
    ap.add_argument("--no-env", action="store_true", help="no environment sensor")
    ap.add_argument("--link-down", action="store_true", help="HVAC link starts down")
    ap.add_argument("--no-extended", dest="extended", action="store_false",
                    help="unit has no extended temperature encoding (step stays 1)")
    ap.add_argument("--fail-cmd", default=d.fail_cmd,
                    choices=["none", "link", "timeout", "mismatch", "unsupported", "range", "busy", "failed"])
    ap.add_argument("--no-cmd-event", action="store_true", help="never send the cmd event")
    ap.add_argument("--cmd-delay", type=float, default=d.cmd_delay)
    ap.add_argument("--latency", type=float, default=d.latency, help="seconds added to every API call")
    ap.add_argument("--wander", action="store_true", help="room temperature and mode change on their own")
    ap.add_argument("--ping", type=float, default=d.ping)
    ap.add_argument("--idle-expiry", type=float, default=d.idle_expiry)
    ap.add_argument("--abs-expiry", type=float, default=d.abs_expiry)
    ap.add_argument("--lockout-base", type=float, default=d.lockout_base)
    ap.add_argument("--lockout-cap", type=float, default=d.lockout_cap)
    ap.add_argument("--global-lockout-cap", type=float, default=d.global_lockout_cap)
    ap.add_argument("--ota-max", type=int, default=d.ota_max)
    ap.add_argument("--ota-chunk-delay", type=float, default=d.ota_chunk_delay)
    ap.add_argument("--ota-result", choices=["ok", "same"], default=d.ota_result,
                    help="'same' keeps the old version after the reboot (rollback)")
    ap.add_argument("--ota-fail", choices=["none", "verify"], default=d.ota_fail)
    ap.add_argument("--reboot-time", type=float, default=d.reboot_time, help="seconds the device stays down")
    ap.add_argument("--reboot-delay", type=float, default=d.reboot_delay, help="seconds from request to reboot")
    ap.add_argument("--setup-finish", type=float, default=d.setup_finish)
    ap.add_argument("--seed", type=int)
    ap.add_argument("--quiet", action="store_true")
    return ap.parse_args(argv)


def main(argv=None):
    ns = parse_args(argv)
    if ns.lang:
        import build_web
        try:
            build_web.write_outputs(build_web.build(ns.lang), ns.web_dir)
        except build_web.BuildError as e:
            print(f"error: {e}", file=sys.stderr)
            return 1
    opts = Options(**{k: v for k, v in vars(ns).items() if k != "lang"})
    if not load_assets(opts.web_dir):
        print(f"error: no web build in {opts.web_dir}; run: python3 e4x-modules/tools/build_web.py --lang en "
              f"--out {opts.web_dir}", file=sys.stderr)
        return 1
    httpd, dev = make_server(opts)
    port = httpd.server_address[1]
    mode = {"first": "first boot setup (no admin password)", "button": "setup mode (button)",
            "closed": "unclaimed, setup window closed", None: "normal"}[opts.setup]
    print(f"mock device on http://{opts.host}:{port}/  mode: {mode}", flush=True)
    if dev.password_plain is None:
        print("admin password: none yet (set it in the setup view)", flush=True)
    else:
        print(f"admin password: {dev.password_plain}", flush=True)
    print("runtime switches: POST /mock/set {fail_cmd,no_cmd_event,link,env_present,drop_sse,down,setup,\n"
          "  ventilate,humidify (true|false|null|\"auto\"),...}", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        dev.stop()
        httpd.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
