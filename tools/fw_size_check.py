#!/usr/bin/env python3
"""
Firmware size gate: the app image must fit one OTA slot of firmware/eye_hub/partitions.csv, with some head room.

  python tools/fw_size_check.py <eye_hub.ino.bin> [--margin 65536]

Also warns when the image no longer fits the old 1.5 MB slots (robots that never got the 0.9.0 USB re-partition
refuse such an update safely; they need one cable flash).
"""
import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PARTS = ROOT / "firmware" / "eye_hub" / "partitions.csv"
OLD_SLOT = 0x180000


def slot_bytes():
    for line in PARTS.read_text().splitlines():
        f = [x.strip() for x in line.split("#", 1)[0].split(",")]
        if len(f) >= 5 and f[0] == "app0":
            return int(f[4], 0)
    raise SystemExit("app0 not found in partitions.csv")


def check(size, margin=65536):
    slot = slot_bytes()
    print(f"firmware {size} bytes, slot {slot} bytes, free {slot - size} ({100 * size / slot:.1f}% used)")
    if size > OLD_SLOT:
        print(f"warning: bigger than the old {OLD_SLOT}-byte slot: robots still on the old layout need a USB flash", file=sys.stderr)
    if size + margin > slot:
        print(f"FAIL: less than {margin} bytes of head room left", file=sys.stderr)
        return False
    return True


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("bin")
    ap.add_argument("--margin", type=int, default=65536)
    a = ap.parse_args()
    sys.exit(0 if check(Path(a.bin).stat().st_size, a.margin) else 1)
