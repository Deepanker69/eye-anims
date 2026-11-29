"""
Plays every animation of the cloud library on the real board over the USB cable and checks that it downloads,
decodes and starts with the right frame count.

  python tests/test_pack_on_device.py [COM9]
"""
import re
import sys
import threading
import time
from pathlib import Path

import serial

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import convert  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
lines, lock = [], threading.Lock()
s = serial.Serial()
s.port = PORT; s.baudrate = 115200; s.timeout = 0.1; s.dtr = False; s.rts = False
s.open()
stop = False


def reader():
    buf = b""
    while not stop:
        d = s.read(256)
        if d:
            buf += d
            while b"\n" in buf:
                l, buf = buf.split(b"\n", 1)
                with lock:
                    lines.append(l.decode(errors="replace").strip())


threading.Thread(target=reader, daemon=True).start()


def send(c):
    s.write((c + "\n").encode())


def wait(prefix, since, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        with lock:
            for l in lines[since:]:
                if l.startswith(prefix):
                    return l
        time.sleep(0.05)
    return None


names = [l.strip() for l in (ROOT / "docs" / "index.txt").read_text().splitlines() if l.strip()]
send("RELOAD")
time.sleep(4)
with lock:
    m = len(lines)
send("LIST")
lst = wait("LIST ", m, 8) or ""
listed = lst[5:].split(",")
passed = failed = 0
missing = [n for n in names if n not in listed]
print(("PASS" if not missing else "FAIL") + f"  the board's list contains all {len(names)} animations", missing or "")
passed += not missing
failed += bool(missing)
for n in names:
    frames, _ = convert.decode((ROOT / "docs" / "anims" / f"{n}.anim").read_bytes())
    with lock:
        m = len(lines)
    send(f"PLAY {n}")
    ev = wait("EVT playing=" + n, m, 25)
    ok = bool(ev) and f"frames={len(frames)}" in ev
    print(("PASS" if ok else "FAIL"), f" {n:14s}", (ev or "no start event")[:70])
    passed += ok
    failed += not ok
    time.sleep(1.2)
send("EYES")
stop = True
print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
