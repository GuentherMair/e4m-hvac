"""A loopback MQTT 3.1.1 broker plus a simulated device, just enough for tools/device_smoke.py.

Not a test module. The "device" publishes what docs/spec/mqtt.md says it publishes
(retained availability, hvac/state, sys/state, one climate discovery message) and
answers every command on <base>/hvac/set with a result.
"""
import json
import socket
import struct
import threading

CMD_ID_BASE = 0x80000000


def topic_matches(flt, topic):
    f, t = flt.split("/"), topic.split("/")
    for i, part in enumerate(f):
        if part == "#":
            return True
        if i >= len(t) or (part != "+" and part != t[i]):
            return False
    return len(f) == len(t)


def varint(n):
    out = bytearray()
    while True:
        b, n = n & 0x7F, n >> 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


class FakeBroker:
    def __init__(self, base="e4m/hvac-a1b2c3", prefix="homeassistant", fw="1.0.0", node="a1b2c3",
                 availability=b"online", discovery=True, answer_commands=True, refuse=0, state_link=False,
                 credentials=None):
        self.base, self.prefix, self.answer, self.refuse = base, prefix, answer_commands, refuse
        self.credentials = credentials  # (user, password) the CONNECT must carry, or None
        self.seen_credentials = []
        self.retained = {}
        if availability is not None:
            self.retained[base + "/availability"] = availability
        self.retained[base + "/hvac/state"] = json.dumps({"link": state_link, "stale": not state_link}).encode()
        self.retained[base + "/sys/state"] = json.dumps(
            {"fw": fw, "ip": "127.0.0.1", "rssi": -50, "uptime_s": 12, "heap_free": 100000, "reset": "power_on"}).encode()
        if discovery:
            self.retained[f"{prefix}/climate/{node}/hvac/config"] = json.dumps(
                {"~": base, "name": None, "unique_id": node + "_hvac", "availability_topic": "~/availability",
                 "device": {"identifiers": ["e4m_" + node], "name": "hvac"}}).encode()
        self.subs = []  # (socket, filters)
        self.lock = threading.Lock()
        self.next_id = 0
        self.stop_flag = False
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def close(self):
        self.stop_flag = True
        try:
            self.srv.close()
        except OSError:
            pass

    def accept(self):
        while not self.stop_flag:
            try:
                s, _ = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self.serve, args=(s,), daemon=True).start()

    @staticmethod
    def send(sock, first, body=b""):
        try:
            sock.sendall(bytes([first]) + varint(len(body)) + body)
        except OSError:
            pass

    def deliver(self, topic, payload, retain=False, only=None):
        body = struct.pack(">H", len(topic)) + topic.encode() + payload
        with self.lock:
            targets = [(s, f) for s, f in self.subs if only is None or s is only]
        for s, filters in targets:
            if any(topic_matches(f, topic) for f in filters):
                self.send(s, 0x30 | (1 if retain else 0), body)

    def read_packet(self, sock):
        def exact(n):
            buf = b""
            while len(buf) < n:
                chunk = sock.recv(n - len(buf))
                if not chunk:
                    raise OSError
                buf += chunk
            return buf
        first = exact(1)[0]
        mult, length = 1, 0
        while True:
            b = exact(1)[0]
            length += (b & 0x7F) * mult
            mult *= 128
            if not b & 0x80:
                break
        return first, exact(length)

    def serve(self, sock):
        try:
            while True:
                first, data = self.read_packet(sock)
                kind = first >> 4
                if kind == 1:
                    code = self.refuse or self.check_credentials(data)
                    self.send(sock, 0x20, bytes([0, code]))
                    if code:
                        return
                elif kind == 8:
                    pid = data[:2]
                    filters, i = [], 2
                    while i < len(data):
                        n = struct.unpack(">H", data[i:i + 2])[0]
                        filters.append(data[i + 2:i + 2 + n].decode())
                        i += 3 + n
                    with self.lock:
                        self.subs.append((sock, filters))
                    self.send(sock, 0x90, pid + bytes(len(filters)))
                    for topic, payload in list(self.retained.items()):
                        if any(topic_matches(f, topic) for f in filters):
                            self.deliver(topic, payload, retain=True, only=sock)
                elif kind == 3:
                    qos = (first >> 1) & 3
                    n = struct.unpack(">H", data[:2])[0]
                    topic = data[2:2 + n].decode()
                    rest = data[2 + n:]
                    if qos:
                        self.send(sock, 0x40, rest[:2])
                        rest = rest[2:]
                    if first & 1:
                        self.retained[topic] = rest
                    self.deliver(topic, rest)
                    if topic == self.base + "/hvac/set" and self.answer:
                        self.command(rest)
                elif kind == 12:
                    self.send(sock, 0xD0)
                elif kind == 14:
                    return
        except OSError:
            pass
        finally:
            with self.lock:
                self.subs = [(s, f) for s, f in self.subs if s is not sock]
            sock.close()

    def check_credentials(self, data):
        """CONNACK code for a CONNECT body: 0, or 5 (not authorised) on wrong credentials."""
        n = struct.unpack(">H", data[:2])[0]
        flags = data[2 + n + 1]
        i = 2 + n + 4  # protocol name, level, flags, keepalive

        def take(i):
            n = struct.unpack(">H", data[i:i + 2])[0]
            return data[i + 2:i + 2 + n].decode(), i + 2 + n
        _, i = take(i)  # client id
        user = password = None
        if flags & 0x80:
            user, i = take(i)
        if flags & 0x40:
            password, i = take(i)
        self.seen_credentials.append((user, password))
        if self.credentials is None or self.credentials == (user, password):
            return 0
        return 5

    def command(self, payload):
        try:
            doc = json.loads(payload)
            err = "invalid" if not isinstance(doc, dict) or any(
                isinstance(v, str) and v == "bogus" for v in doc.values()) else None
        except ValueError:
            err = "json"
        self.next_id += 1
        res = {"id": CMD_ID_BASE + self.next_id, "ok": err is None}
        if err:
            res["error"] = err
        self.deliver(self.base + "/hvac/result", json.dumps(res).encode())
