#!/usr/bin/env python3
"""Print the app image size per PlatformIO env against the OTA slot.

Usage: size_report.py [--partitions CSV] [ENV...]
Exit 1 when an image is missing or leaves less than MIN_FREE of the smallest
app slot of the partition table free.
"""
import argparse
import os
import sys

import partition_table

ROOT = partition_table.ROOT
DEFAULT_ENVS = ("atoms3", "atoms3-nobsec", "atoms3-env4")
MIN_FREE = 0.10


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("envs", nargs="*", default=list(DEFAULT_ENVS))
    ap.add_argument("--partitions", default=partition_table.DEFAULT_CSV,
                    help="partition table (default: partitions.csv)")
    args = ap.parse_args(argv)
    try:
        slot = partition_table.smallest_app_slot(
            partition_table.load(args.partitions))
    except (OSError, ValueError) as exc:
        print("size_report: %s" % exc, file=sys.stderr)
        return 1
    limit = int(slot * (1 - MIN_FREE))
    failed = False
    print("%-15s %10s %10s %10s %6s" % ("env", "image", "limit", "slot", "used"))
    for env in args.envs:
        path = os.path.join(ROOT, ".pio", "build", env, "firmware.bin")
        if not os.path.isfile(path):
            print("%-15s missing image" % env)
            failed = True
            continue
        size = os.path.getsize(path)
        failed |= size > limit
        print("%-15s %10d %10d %10d %5.1f%%  %s" % (
            env, size, limit, slot, 100.0 * size / slot,
            "OVER LIMIT" if size > limit else "ok"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
