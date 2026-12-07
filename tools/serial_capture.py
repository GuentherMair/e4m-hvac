#!/usr/bin/env python3
"""Bounded serial capture (macOS has no `timeout`; never use an open monitor).

Usage: serial_capture.py PORT SECONDS [--reset] [--until REGEX]
Run with the PlatformIO penv python (has pyserial). --reset pulses EN via RTS
so the capture starts at the first boot line (USB-Serial-JTAG safe: IO0 stays
high). The port is reopened when the chip restarts and USB re-enumerates.
Never hold RTS for long: a held reset can wedge the host-side CDC driver.
"""
import re
import sys
import time

import serial


def main(argv):
    port, seconds = argv[0], float(argv[1])
    reset = "--reset" in argv
    until = re.compile(argv[argv.index("--until") + 1]) if "--until" in argv else None

    def open_port():
        ser = serial.Serial()
        ser.port, ser.baudrate, ser.timeout = port, 115200, 0.2
        ser.dtr = False
        ser.rts = False
        ser.open()
        return ser

    ser = open_port()
    if reset:
        ser.rts = True
        time.sleep(0.1)
        ser.rts = False

    deadline = time.monotonic() + seconds
    buf = b""
    while time.monotonic() < deadline:
        try:
            chunk = ser.read(4096)
        except (serial.SerialException, OSError):
            ser.close()
            time.sleep(0.3)
            try:
                ser = open_port()
            except (serial.SerialException, OSError):
                pass
            continue
        if not chunk:
            continue
        buf += chunk
        sys.stdout.write(chunk.decode("utf-8", "replace"))
        sys.stdout.flush()
        if until and until.search(buf.decode("utf-8", "replace")):
            break
    ser.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
