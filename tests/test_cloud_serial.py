"""
Internet control on the real robot (firmware >= 0.11.0, Wi-Fi up, needs node): reads the link code over the USB cable,
then tests/test_cloud_e2e.js talks to the robot ONLY through the public MQTT broker, like a phone in Safari would.
Afterwards: the link QR on the Info screen decodes to the same code, CLOUD NEWKEY locks the old code out, and the
robot's memory is healthy.

  python tests/test_cloud_serial.py COM9
"""
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"


def code_of(d):
    r = d.cmd("CLOUD", "CLOUD")
    return (r.split("code=", 1)[1].strip() if r and "code=" in r else ""), r


def e2e(code):
    p = subprocess.run(["node", str(ROOT / "tests" / "test_cloud_e2e.js"), code], capture_output=True, text=True, timeout=180)
    print("\n".join("   " + l for l in p.stdout.strip().splitlines()))
    return p.returncode == 0, p.stdout


def main():
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    state = None
    for _ in range(30):
        code, r = code_of(d)
        state = r.split("state=")[1].split()[0] if r and "state=" in r else None
        if state == "2":
            break
        time.sleep(1)
    check("robot is online at the broker (state=2)", state == "2", r)
    check("link code looks right", code.startswith("EB1.") and len(code) == 26, code)
    heap0 = int(d.status().get("heap", 0))
    ok, out = e2e(code)
    check("end-to-end over the internet: all checks pass", ok, out[-300:])

    # the link QR on the Info screen carries the same code
    try:
        import cv2
        import numpy as np
        d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.3)
        for _ in range(3):
            d.send("TAP"); time.sleep(0.5)
        d.send("HOLD"); d.wait(lambda l: l.startswith("EVT menu_pick="), 5); time.sleep(0.6)
        d.send("TAP")
        check("Info page 2 is the link code", d.wait(lambda l: l.startswith("EVT info="), 5) == "EVT info=link")
        time.sleep(0.6)
        shot = d.cmd("SHOT", "SHOT")
        buf = bytes.fromhex(shot[5:])
        img = np.zeros((64, 128), np.uint8)
        for y in range(64):
            for x in range(128):
                if buf[(y // 8) * 128 + x] & (1 << (y % 8)):
                    img[y, x] = 255
        text = cv2.QRCodeDetector().detectAndDecode(cv2.resize(img, None, fx=6, fy=6, interpolation=cv2.INTER_NEAREST))[0]
        check("link QR on the robot's screen = the link code", text == code, repr(text))
        d.cmd("EYES", "OK eyes")
    except ImportError:
        print("      (skipped QR decode: pip install opencv-python-headless numpy)")

    # a new key locks every old phone out
    old = code
    d.cmd("CLOUD NEWKEY", "CLOUD")
    new, _ = code_of(d)
    check("CLOUD NEWKEY makes a new code", new.startswith("EB1.") and new != old, new)
    for _ in range(30):
        if code_of(d)[1] and "state=2" in code_of(d)[1]:
            break
        time.sleep(1)
    p = subprocess.run(["node", "-e", f"""
const C=require({str(ROOT / 'docs' / 'app' / 'cloud.js')!r});
(async()=>{{ const got=[]; const c=await C.connect(C.parseCode({old!r}), l=>got.push(l)); await c.send('STATUS');
  await new Promise(r=>setTimeout(r,6000)); console.log(got.length); c.close(); process.exit(0); }})();"""],
                       capture_output=True, text=True, timeout=60)
    check("the old code gets no answer any more", p.stdout.strip() == "0", p.stdout + p.stderr)
    ok, _ = e2e(new)
    check("the new code works", ok)
    time.sleep(2)
    heap1 = int(d.status().get("heap", 0))
    print(f"      free heap: {heap0} before, {heap1} after")
    check("memory healthy (> 60 KB free, no big drop)", heap1 > 60000 and heap1 > heap0 - 8000, f"{heap0} -> {heap1}")
    d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
