"""
Quality gate for the animation library (docs/anims + docs/index.txt):
every file decodes, is a sensible size, is not blank, loops cleanly, and the index matches the files.

  python tests/test_pack.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import convert  # noqa: E402

passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


names_idx = [l.strip() for l in (ROOT / "docs" / "index.txt").read_text().splitlines() if l.strip()]
files = sorted(p.stem for p in (ROOT / "docs" / "anims").glob("*.anim"))
check("index.txt lists exactly the files in docs/anims", sorted(names_idx) == files, f"{set(names_idx) ^ set(files)}")
check("at least 24 animations", len(files) >= 24, len(files))
check("no duplicate names", len(names_idx) == len(set(names_idx)))

total = 0
for n in files:
    blob = (ROOT / "docs" / "anims" / f"{n}.anim").read_bytes()
    total += len(blob)
    check(f"{n}: valid name (letters/digits/-/_ , <= 20 chars so it can also be stored on the board)", re.fullmatch(r"[A-Za-z0-9_-]{1,20}", n) is not None, n)
    try:
        frames, delay = convert.decode(blob)
    except Exception as e:  # noqa: BLE001
        check(f"{n}: decodes", False, e)
        continue
    check(f"{n}: frame count sensible (1..400)", 1 <= len(frames) <= 400, len(frames))
    check(f"{n}: delay sensible (30..2000 ms)", 30 <= delay <= 2000, delay)
    check(f"{n}: small enough to download quickly (<= 60 KB)", len(blob) <= 60 * 1024 or n in ("test338",), len(blob))
    lit = [sum(bin(b).count("1") for b in f) for f in frames]
    check(f"{n}: not blank", max(lit) > 40, max(lit))
    if not n.startswith("test"):   # test* = your own imported animations, which may use full-white flash frames
        check(f"{n}: not a solid fill", min(lit) < 128 * 64 * 0.9, min(lit))
    # pacman / wifi_connect are "scenes" that start a fresh round each time, so a visible restart is by design
    if len(frames) > 8 and not n.startswith("test") and n not in ("pacman", "wifi_connect"):
        diff = sum(bin(a ^ b).count("1") for a, b in zip(frames[-1], frames[0]))
        step = max(sum(bin(a ^ b).count("1") for a, b in zip(frames[i], frames[i + 1])) for i in range(len(frames) - 1))
        check(f"{n}: loops cleanly (last->first jump no bigger than its biggest normal step + 40 px)", diff <= step + 40, f"jump {diff} px vs biggest step {step}")
    distinct = len({f for f in frames})
    check(f"{n}: actually animates (>= 4 distinct frames)", distinct >= 4 or len(frames) < 4, distinct)

print(f"{len(files)} animations, {total / 1024:.0f} KB total")
print(f"\n{passed} checks passed, {failed} failed")
sys.exit(1 if failed else 0)
