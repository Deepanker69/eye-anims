"""
Offline tests for EyeScript (tools/eyescript.py): language semantics, compile errors, runtime errors,
the file validator (including a fuzzer: no damaged file may crash it or slip through), the published games
and the game catalog.

  python tests/test_eyescript.py
"""
import json
import random
import struct
import sys
import zlib
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import eyescript as es  # noqa: E402
from eyescript_cases import SEMANTICS, RUNTIME_ERRORS, DRAWING, COMPILE_ERRORS  # noqa: E402

passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


def run(src, frames=0, tap=0):
    """Same procedure as the board's SCRIPT RUN: init, then `frames` updates with a tap every `tap` frames."""
    vm = es.VM(es.compile_source(src))
    st = vm.start()
    f = 0
    while st == "done" and f < frames:
        t = int(tap > 0 and f % tap == 0)
        st = vm.step(t, t)
        f += 1
    return vm, st, f


# ---- semantics
for name, src, frames, tap, want in SEMANTICS:
    try:
        vm, st, _ = run(src, frames, tap)
        if want is not None:
            check(f"semantics {name}", vm.out == want, f"\n   got  {vm.out}\n   want {want}")
        else:
            check(f"semantics {name} runs", st in ("done", "gameover"), st)
    except Exception as e:  # noqa: BLE001
        check(f"semantics {name}", False, repr(e))

# random() is deterministic for a given seed and stays in range
vm, _, _ = run(SEMANTICS[[c[0] for c in SEMANTICS].index("random")][1])
check("rnd stays in 1..6", all(1 <= v <= 6 for v in vm.out[:6]), vm.out)
check("rnd(10,10) == 10 and swapped bounds work", vm.out[6] == 10 and vm.out[7] == 1, vm.out)
vm2, _, _ = run(SEMANTICS[[c[0] for c in SEMANTICS].index("random")][1])
check("rnd is repeatable with the same seed", vm.out == vm2.out)

# ---- runtime errors: reported with the right code, never a Python crash
for name, src, frames, tap, want in RUNTIME_ERRORS:
    try:
        run(src, frames, tap)
        check(f"runtime error {name}", False, "no error raised")
    except es.EsError as e:
        check(f"runtime error {name} -> {want}", es.ERR_NAMES[e.code] == want, es.ERR_NAMES[e.code])

# ---- compile errors: clear message with a line number
for name, src, want in COMPILE_ERRORS:
    try:
        es.compile_source(src)
        check(f"compile error {name}", False, "compiled without error")
    except es.CompileError as e:
        check(f"compile error {name}", want in str(e) and str(e).startswith("line "), str(e))

try:
    es.compile_source("fn update() {\n\n  x = 1;\n}")
except es.CompileError as e:
    check("error points at the right line", e.line == 3, e.line)

# ---- drawing cases run without errors (the board compares the pixels)
for name, src, frames, tap in DRAWING:
    try:
        vm, st, _ = run(src, frames, tap)
        check(f"drawing {name} runs", st == "done", st)
    except Exception as e:  # noqa: BLE001
        check(f"drawing {name} runs", False, repr(e))

# ---- file validator
good = es.compile_source(DRAWING[3][1])
check("valid file loads", es.load(good).title == "game")
check("disassembler works", "func" in es.disasm(good))


def rejects(data, code=None):
    try:
        es.load(bytes(data))
        return False
    except es.EsError as e:
        return code is None or e.code == code


def with_crc(body):
    body = bytes(body)
    return body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


check("empty file rejected", rejects(b"", es.E_BAD_FILE))
check("wrong magic rejected", rejects(b"XXXX" + good[4:], es.E_BAD_FILE))
check("flipped bit rejected (CRC)", rejects(good[:50] + bytes([good[50] ^ 1]) + good[51:], es.E_BAD_FILE))
check("truncated file rejected", rejects(good[:-10], es.E_BAD_FILE))
check("oversized file rejected", rejects(good + bytes(40000), es.E_BAD_FILE))
check("future format version rejected", rejects(with_crc(good[:4] + b"\x02" + good[5:-4]), es.E_BAD_FILE))
body = bytearray(good[:-4]); body[5] = 0
check("fps 0 rejected", rejects(with_crc(body), es.E_BAD_FILE))

P = es.load(good)
code_off = len(good) - 4 - len(P.code)


def patched(off, val):
    b = bytearray(good[:-4]); b[code_off + off] = val
    return with_crc(b)


check("unknown opcode rejected", rejects(patched(0, 250), es.E_BAD_CODE))
ok = 0
for off in range(len(P.code)):   # change every opcode into RET: must be valid or cleanly rejected
    try:
        es.load(patched(off, es.OP["RET"]))
    except es.EsError:
        pass
    ok += 1
check("every single-opcode change is handled", ok == len(P.code))

# fuzz: random byte changes with a fixed CRC. The validator must reject or accept; accepted programs must then
# run without anything but EsError (a crash here would mean the C VM could misbehave on the same file).
rng = random.Random(7)
crashes, accepted = [], 0
for i in range(3000):
    b = bytearray(good[:-4])
    for _ in range(rng.randint(1, 4)):
        p = rng.randrange(len(b))
        b[p] = rng.randrange(256)
    data = with_crc(b)
    try:
        vm = es.VM(data)
    except es.EsError:
        continue
    except Exception as e:  # noqa: BLE001
        crashes.append(("load", i, repr(e)))
        continue
    accepted += 1
    try:
        st = vm.start()
        for _ in range(5):
            if st != "done":
                break
            st = vm.step(1, 1)
    except es.EsError:
        pass
    except Exception as e:  # noqa: BLE001
        crashes.append(("run", i, repr(e)))
check("fuzz: 3000 damaged files never crash the loader or the VM", not crashes, crashes[:3])
check("fuzz: some damaged-but-valid files were exercised", accepted > 50, accepted)

# ---- built-in faces (faces/*.es -> firmware/eye_hub/face_<id>.h): must never error, stay cheap, and react to taps
for src in sorted((ROOT / "faces").glob("*.es")):
    fid = src.stem
    data = es.compile_source(src.read_text(), fid)
    hdr = ROOT / "firmware" / "eye_hub" / f"face_{fid}.h"
    check(f"face {fid}: firmware header exists", hdr.exists())
    if hdr.exists():
        nums = [int(x, 16) for x in __import__("re").findall(r"0x([0-9a-f]{2})", hdr.read_text())]
        check(f"face {fid}: firmware header matches the source (run tools/build_games.py)", bytes(nums) == data)
    vm = es.VM(data)
    vm.rng = 3
    st, worst, frames_lit = vm.start(), 0, 0
    r = random.Random(fid)
    try:
        for fr in range(20000):                       # ~11 minutes of life with random touches
            st = vm.step(int(r.random() < 0.01), int(r.random() < 0.02))
            worst = max(worst, vm.last_steps)
            frames_lit += any(vm.screen.px)
        check(f"face {fid}: 20000 frames without errors", st == "done", st)
        check(f"face {fid}: never calls gameover", st != "gameover")
        check(f"face {fid}: something is drawn in almost every frame", frames_lit > 19000, frames_lit)
        check(f"face {fid}: worst frame < 2% of the budget", worst < es.BUDGET * 0.02, worst)
    except es.EsError as e:
        check(f"face {fid}: 20000 frames without errors", False, str(e))
c = es.Compiler((ROOT / "faces" / "eyes.es").read_text(), "eyes")
eyes = c.compile()
vm = es.VM(eyes)
vm.start()
for f in range(30):
    vm.step()
for f in (0, 6, 12, 18):                              # 4 quick taps: love, and more taps keep the hearts
    vm.step(1, 0)
    for _ in range(5):
        vm.step()
check("eyes: 3+ quick taps show the hearts (LOVE mood)", vm.g[c.globals["mood"]] == 5, vm.g[c.globals["mood"]])

# ---- the published games and the catalog (docs/games)
gdir = ROOT / "docs" / "games"
idx_path = gdir / "index.json"
if idx_path.exists():
    idx = json.loads(idx_path.read_text())
    check("catalog has version 1", idx.get("v") == 1)
    games = idx.get("games", [])
    check("catalog lists at least 3 games", len(games) >= 3, len(games))
    ids = [g["id"] for g in games]
    check("game ids are unique", len(ids) == len(set(ids)))
    for g in games:
        gid = g["id"]
        f = gdir / g["file"]
        check(f"{gid}: file exists", f.exists())
        if not f.exists():
            continue
        data = f.read_bytes()
        check(f"{gid}: size matches catalog", len(data) == g["size"])
        check(f"{gid}: sha256 matches catalog", hashlib.sha256(data).hexdigest() == g["sha256"])
        check(f"{gid}: format", g.get("format") == es.FORMAT_VERSION)
        check(f"{gid}: id is short lowercase", gid == gid.lower() and 1 <= len(gid) <= 12 and gid not in ("flappy", "dino"))
        check(f"{gid}: title ok", 1 <= len(g["title"]) <= 16 and "," not in g["title"] and ":" not in g["title"])
        src = ROOT / "games" / f"{gid}.es"
        check(f"{gid}: source exists and builds to the same bytes", src.exists() and es.compile_source(src.read_text(), gid) == data)
        # play it: random taps / holds for 3000 frames, restarting after game over; no runtime error allowed
        try:
            vm = es.VM(data)
            vm.rng = 99
            st, overs, r = vm.start(), 0, random.Random(gid)
            for fr in range(3000):
                if st == "gameover":
                    overs += 1
                    st = vm.start()
                    continue
                d = int(r.random() < 0.3)
                st = vm.step(int(r.random() < 0.08), d)
            check(f"{gid}: 3000 frames of random play without errors", True)
            check(f"{gid}: random play reaches game over (game can end)", overs >= 1, overs)
        except es.EsError as e:
            check(f"{gid}: 3000 frames of random play without errors", False, str(e))
        # each frame must leave plenty of budget (the board is ~20x slower than the budget limit allows)
        vm = es.VM(data)
        vm.start()
        worst = 0
        for fr in range(600):
            if vm.step(fr % 10 == 0, fr % 3 == 0) == "gameover":
                vm.start()
            worst = max(worst, vm.last_steps)
        check(f"{gid}: worst frame uses < 15% of the instruction budget", worst < es.BUDGET * 0.15, worst)
else:
    check("docs/games/index.json exists", False)

print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
