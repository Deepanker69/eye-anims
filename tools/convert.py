#!/usr/bin/env python3
"""
Convert OLED Animation Maker .ino sketches into compact .anim files for the
ESP32 cloud player, and keep docs/index.txt (list of animation names) up to date.

Usage:
  python convert.py NAME=path/to/sketch.ino [NAME2=other.ino ...]
  python convert.py --rebuild-index          (just rescan docs/anims)

.anim format (little endian):
  4 bytes  magic "ANIM"
  u16      frame count
  u16      delay per frame in ms
  data     for each frame: (frame XOR previous frame), 1024 bytes, run-length coded:
             0x00 N   -> N zero bytes (N = 1..255)
             other b  -> literal byte b
           (the first frame is XORed with all zeros)
"""
import re
import struct
import sys
from pathlib import Path

FRAME_BYTES = 1024
ROOT = Path(__file__).resolve().parent.parent
ANIMS = ROOT / "docs" / "anims"
INDEX = ROOT / "docs" / "index.txt"


def parse_ino(path):
    text = Path(path).read_text(encoding="utf-8", errors="replace")
    found = re.findall(r"PROGMEM\s+frame(\d+)\s*\[\s*\d+\s*\]\s*=\s*\{(.*?)\}\s*;", text, re.S)
    frames = {}
    for num, body in found:
        data = bytes(int(h, 16) for h in re.findall(r"0x([0-9a-fA-F]{2})", body))
        if len(data) != FRAME_BYTES:
            raise ValueError(f"frame{num} has {len(data)} bytes, expected {FRAME_BYTES}")
        frames[int(num)] = data
    if not frames:
        raise ValueError("no frames found")
    ordered = [frames[i] for i in sorted(frames)]
    m = re.search(r"millis\(\)\s*-\s*lastMs\s*>=\s*(\d+)", text)
    delay = int(m.group(1)) if m else 100
    return ordered, delay


def rle_encode(delta):
    out = bytearray()
    i = 0
    n = len(delta)
    while i < n:
        b = delta[i]
        if b == 0:
            j = i
            while j < n and delta[j] == 0 and j - i < 255:
                j += 1
            out += bytes([0, j - i])
            i = j
        else:
            out.append(b)
            i += 1
    return bytes(out)


def encode(frames, delay):
    out = bytearray(b"ANIM" + struct.pack("<HH", len(frames), delay))
    prev = bytes(FRAME_BYTES)
    for f in frames:
        delta = bytes(a ^ b for a, b in zip(f, prev))
        out += rle_encode(delta)
        prev = f
    return bytes(out)


def decode(blob):
    assert blob[:4] == b"ANIM"
    count, delay = struct.unpack("<HH", blob[4:8])
    data = blob[8:]
    frames, prev, cur, i = [], bytes(FRAME_BYTES), bytearray(), 0
    while len(frames) < count:
        b = data[i]
        i += 1
        if b == 0:
            cur += bytes(data[i])
            i += 1
        else:
            cur.append(b)
        if len(cur) == FRAME_BYTES:
            f = bytes(a ^ p for a, p in zip(cur, prev))
            frames.append(f)
            prev, cur = f, bytearray()
    return frames, delay


def rebuild_index():
    ANIMS.mkdir(parents=True, exist_ok=True)
    names = sorted(p.stem for p in ANIMS.glob("*.anim"))
    INDEX.write_text("\n".join(names) + ("\n" if names else ""), encoding="utf-8")
    print(f"index.txt: {len(names)} animation(s): {', '.join(names)}")


def main(argv):
    if not argv:
        print(__doc__)
        return 1
    ANIMS.mkdir(parents=True, exist_ok=True)
    for arg in argv:
        if arg == "--rebuild-index":
            continue
        name, _, path = arg.partition("=")
        if not path:
            print(f"skip '{arg}': use NAME=path")
            continue
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", name):
            print(f"skip '{name}': use letters, digits, - or _ (max 32)")
            continue
        frames, delay = parse_ino(path)
        blob = encode(frames, delay)
        back, back_delay = decode(blob)
        assert back == frames and back_delay == delay, "round-trip check failed"
        (ANIMS / f"{name}.anim").write_bytes(blob)
        raw = len(frames) * FRAME_BYTES
        print(f"{name}: {len(frames)} frames @ {delay} ms, {raw} -> {len(blob)} bytes "
              f"({raw / len(blob):.1f}x smaller)")
    rebuild_index()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
