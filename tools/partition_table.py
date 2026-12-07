"""Read partitions.csv, the one source of flash sizes for the tools.

Syntax as in ESP-IDF's gen_esp32part.py: '#' comment lines, numbers in hex,
decimal or with a K/M suffix, and an empty offset follows the previous
partition (aligned). Only name, type, subtype, offset and size are read.
"""
import collections
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_CSV = os.path.join(ROOT, "partitions.csv")
FIRST_FREE = 0x9000  # after the bootloader and the table at 0x8000
APP_ALIGN = 0x10000
DATA_ALIGN = 0x1000

Partition = collections.namedtuple("Partition", "name type subtype offset size")


def _number(text):
    text = text.strip().lower()
    scale = 1
    if text.endswith("k"):
        scale, text = 1024, text[:-1]
    elif text.endswith("m"):
        scale, text = 1024 * 1024, text[:-1]
    return int(text, 0) * scale


def parse(text):
    parts = []
    free = FIRST_FREE
    for no, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        fields = [f.strip() for f in line.split(",")]
        try:
            if len(fields) < 5:
                raise ValueError("want name, type, subtype, offset, size")
            name, ptype, subtype, offset, size = fields[:5]
            align = APP_ALIGN if ptype == "app" else DATA_ALIGN
            start = _number(offset) if offset else -(-free // align) * align
            length = _number(size)
        except ValueError as exc:
            raise ValueError("partitions line %d: %s" % (no, exc)) from None
        parts.append(Partition(name, ptype, subtype, start, length))
        free = start + length
    return parts


def load(path=DEFAULT_CSV):
    with open(path, encoding="utf-8") as f:
        return parse(f.read())


def smallest_app_slot(parts):
    sizes = [p.size for p in parts if p.type == "app"]
    if not sizes:
        raise ValueError("partitions: no app partition")
    return min(sizes)
