"""
On-board cross-check for EyeScript: the C VM on the robot must give exactly the same results as the reference VM
(tools/eyescript.py) - same print() values, same errors at the same instruction, same validator verdicts on
damaged files, and the same screen, pixel for pixel. Also measures the VM speed on the board.

  python tests/test_eyescript_device.py COM9

Needs firmware >= 0.7.0 and the USB cable (SCRIPT commands are serial-only). The first run also extracts the
board's 5x7 font into tools/glcdfont.bin (from Adafruit GFX, BSD licence) so the PC renderer can draw text.
"""
import random
import struct
import sys
import time
import zlib
from pathlib import Path

import serial

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
import eyescript as es  # noqa: E402
from eyescript_cases import SEMANTICS, RUNTIME_ERRORS, DRAWING  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS  {name}")
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


class Dev:
    def __init__(self, port):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 0.1
        s.dtr = False   # do not reset the board
        s.rts = False
        s.open()
        self.s = s
        time.sleep(0.3)
        s.reset_input_buffer()

    def lines(self, timeout):
        """Complete lines only (readline() hands back half a line when its timeout hits)."""
        t0 = time.time()
        while time.time() - t0 < timeout:
            chunk = self.s.readline()
            if not chunk:
                continue
            self.part = getattr(self, "part", b"") + chunk
            if not self.part.endswith(b"\n"):
                continue
            ln, self.part = self.part.decode(errors="replace").strip(), b""
            if ln:
                yield ln

    def cmd(self, line, want, timeout=4):
        self.s.write((line + "\n").encode())
        for ln in self.lines(timeout):
            if ln.startswith(want):
                return ln
            if ln.startswith("ERR"):
                return ln
        return None

    def run_script(self, data, frames, tap, timeout=30):
        """Upload + run. Returns (prints, end-fields dict, screen bytes) or None."""
        r = self.cmd(f"SCRIPT BEGIN {len(data)}", "OK script begin")
        if not r or r.startswith("ERR"):
            return None
        for i in range(0, len(data), 64):
            r = self.cmd("SCRIPT DATA " + data[i:i + 64].hex(), "OK script")
            if not r or r.startswith("ERR"):
                return None
        self.s.write(f"SCRIPT RUN {frames} {tap}\n".encode())
        prints, end, shot = [], None, None
        for ln in self.lines(timeout):
            if ln.startswith("EVT print="):
                prints.append(int(ln.split("=", 1)[1]))
            elif ln.startswith("EVT script=end"):
                end = dict(kv.split("=", 1) for kv in ln.split()[1:])
                if end.get("status") == "load":
                    return prints, end, None
            elif ln.startswith("SCRIPTSHOT "):
                shot = bytes.fromhex(ln.split()[1])
                return prints, end, shot
        return None


def reference(data, frames, tap):
    """Reference VM, same procedure as runScriptTest() in the firmware."""
    out = {"prints": [], "status": None, "frames": 0, "score": 0, "err": 0, "pc": 0, "screen": None}
    try:
        vm = es.VM(data)
    except es.EsError as e:
        out.update(status="load", err=e.code, pc=e.pc)
        return out
    try:
        st = vm.start()
        f = 0
        while st == "done" and f < frames:
            t = int(tap > 0 and f % tap == 0)
            st = vm.step(t, t)
            f += 1
        out.update(status=st, frames=f, score=vm.gameover_score or 0)
    except es.EsError as e:
        out.update(status="error", frames=f if "f" in dir() else 0, err=e.code, pc=e.pc)
    out["prints"] = vm.out
    out["screen"] = vm.screen.to_ssd1306()
    out["frame_count"] = vm.frame
    return out


def compare(name, data, frames, tap, dev, screen=True):
    ref = reference(data, frames, tap)
    got = dev.run_script(data, frames, tap)
    if got is None:
        check(f"{name}: board ran it", False, "no reply")
        return None
    prints, end, shot = got
    check(f"{name}: same status ({ref['status']})", end["status"] == ref["status"], f"board {end}")
    check(f"{name}: same print() values", prints == ref["prints"], f"\n   board {prints}\n   ref   {ref['prints']}")
    if ref["status"] in ("error", "load"):
        check(f"{name}: same error + instruction ({es.ERR_NAMES[ref['err']]} @ {ref['pc']})",
              int(end["err"]) == ref["err"] and int(end["pc"]) == ref["pc"], f"board err={end['err']} pc={end['pc']}")
    if ref["status"] == "gameover":
        check(f"{name}: same score", int(end["score"]) == ref["score"], f"board {end['score']} ref {ref['score']}")
    if screen and shot is not None and ref["screen"] is not None:
        same = shot == ref["screen"]
        extra = ""
        if not same:
            a, b = es.Screen(), es.Screen()
            a.from_ssd1306(shot)
            b.from_ssd1306(ref["screen"])
            diff = [(i % 128, i // 128) for i in range(128 * 64) if a.px[i] != b.px[i]]
            extra = f"{len(diff)} pixels differ, first {diff[:8]}"
            a.png(str(ROOT / "tests" / f"_diff_{name}_board.png"))
            b.png(str(ROOT / "tests" / f"_diff_{name}_pc.png"))
        check(f"{name}: identical screen", same, extra)
    return got


def extract_font(shot):
    scr = es.Screen()
    scr.from_ssd1306(shot)
    rows = [" !\"#$%&'()*+,-./0123", "456789:;<=>?@ABCDEFGH", "IJKLMNOPQRSTUVWXYZ[\\]", "^_`abcdefghijklmnopqr", "stuvwxyz{|}~"]
    font = bytearray(256 * 5)
    for r, s in enumerate(rows):
        for i, ch in enumerate(s):
            for c in range(5):
                b = 0
                for j in range(8):
                    if scr.get(i * 6 + c, r * 8 + j):
                        b |= 1 << j
                font[ord(ch) * 5 + c] = b
    return bytes(font)


def main():
    dev = Dev(PORT)
    st = dev.cmd("STATUS", "STATUS")
    check("board answers STATUS", st is not None, st)
    if not st:
        sys.exit(1)
    ver = st.split("v=")[1].split()[0]
    check("firmware >= 0.7.0", es_ver(ver) >= (0, 7, 0), ver)
    flip = st.split("flip=")[1].split()[0]
    autoupd = st.split("autoupdate=")[1].split()[0] if "autoupdate=" in st else "1"
    dev.cmd("SET flip 0", "OK flip")
    dev.cmd("SET autoupdate 0", "OK autoupdate")
    try:
        dev.cmd("SCRIPT BEGIN 100", "OK script begin")
        check("SCRIPT RUN refused while the upload is incomplete", (dev.cmd("SCRIPT RUN 1 0", "ERR") or "").startswith("ERR"))
        check("SCRIPT DATA refuses bad hex", (dev.cmd("SCRIPT DATA zz", "ERR") or "").startswith("ERR"))
        check("SCRIPT BEGIN rejects a silly size", (dev.cmd("SCRIPT BEGIN 99999999", "ERR") or "").startswith("ERR"))

        # 1) font: the board draws every character; the PC renderer uses exactly those bitmaps from now on
        font_src = [c for c in DRAWING if c[0] == "font"][0]
        got = dev.run_script(es.compile_source(font_src[1]), 0, 0)
        check("font case ran", got is not None and got[2] is not None)
        if got and got[2]:
            font = extract_font(got[2])
            check("font looks sane ('A' has pixels, ' ' is empty)", any(font[65 * 5:65 * 5 + 5]) and not any(font[32 * 5:32 * 5 + 5]))
            if es.Screen().font != font:
                Path(es.FONT_FILE).write_bytes(font)
                print(f"      wrote {es.FONT_FILE}")

        # 2) language semantics, errors, drawing
        for name, src, frames, tap, _want in SEMANTICS:
            compare(name, es.compile_source(src), frames, tap, dev)
        for name, src, frames, tap, _want in RUNTIME_ERRORS:
            compare(name, es.compile_source(src), frames, tap, dev)
        for name, src, frames, tap in DRAWING:
            compare(name, es.compile_source(src), frames, tap, dev)

        # 3) the published games: 400 frames of scripted play, same final screen
        for g in sorted((ROOT / "games").glob("*.es")):
            compare(f"game {g.stem}", es.compile_source(g.read_text(), g.stem), 400, 7, dev)

        # 4) damaged files: the C validator must give the same verdict as the reference
        base = es.compile_source(DRAWING[3][1])
        rng = random.Random(11)
        agree, total = 0, 40
        for i in range(total):
            b = bytearray(base[:-4])
            for _ in range(rng.randint(1, 3)):
                b[rng.randrange(es.HEADER_SIZE, len(b))] = rng.randrange(256)
            data = bytes(b) + struct.pack("<I", zlib.crc32(bytes(b)) & 0xFFFFFFFF)
            ref = reference(data, 3, 1)
            got = dev.run_script(data, 3, 1)
            ok = got is not None and got[1]["status"] == ref["status"] and int(got[1]["err"]) == ref["err"] \
                and int(got[1]["pc"]) == ref["pc"] and got[0] == ref["prints"]
            if ok and got[2] is not None and ref["screen"] is not None:
                ok = got[2] == ref["screen"]
            agree += ok
            if not ok:
                print(f"      damaged file {i}: ref {ref['status']} err={ref['err']} pc={ref['pc']}  board {got[1] if got else None}")
        check(f"damaged files: board and reference agree on all {total}", agree == total, f"{agree}/{total}")
        check("board still alive after the damaged files", dev.cmd("PING", "PONG") == "PONG")

        # 5) speed: a long loop of known length, timed on the board
        bench = es.compile_source("var t0; fn update() {} fn init() { var s = 0; t0 = ms(); "
                                  "for (var i = 0; i < 12000; i++) { s += i & 7; } print(ms() - t0); }")
        vm = es.VM(bench)
        vm.start()
        steps = vm.last_steps
        got = dev.run_script(bench, 0, 0)
        if got and got[0]:
            ms = max(got[0][0], 1)
            rate = steps / ms * 1000
            print(f"      VM speed on the board: {steps} instructions in {ms} ms = {rate / 1e6:.2f} M instructions/s")
            check("VM runs at least 1 M instructions/s", rate >= 1e6, rate)
            check("full budget (200k) fits in 1/5 s", es.BUDGET / rate < 0.2, es.BUDGET / rate)
    finally:
        dev.cmd(f"SET flip {flip}", "OK flip")
        dev.cmd(f"SET autoupdate {autoupd}", "OK autoupdate")
    print(f"\n{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


def es_ver(v):
    return tuple(int(x) for x in v.split("."))


if __name__ == "__main__":
    main()
