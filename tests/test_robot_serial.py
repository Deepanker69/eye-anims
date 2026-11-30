"""
Firmware >= 0.9.0 on the real robot (USB cable, Wi-Fi up): touch-to-pair for phones, night mode, an animation played
from the app returns to the eyes by itself, the 4-item menu (Clock & Weather merged), removed commands are gone, and the
animation / game lists come back from the cache right after a restart (before Wi-Fi is up).

Bluetooth is simulated with the serial-only BLESIM command (the PC's Bluetooth adapter is not reliable); TAP / HOLD
stand in for a finger on the sensor.

  python tests/test_robot_serial.py COM9
"""
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
ESPTOOL = Path(os.environ.get("LOCALAPPDATA", "")) / "Arduino15/packages/esp32/tools/esptool_py/4.6/esptool.exe"
TOK_A = "a1b2c3d4e5f60718293a4b5c6d7e8f90"
TOK_B = "ffeeddccbbaa99887766554433221100"


def lit(shot):
    hexs = shot.split(" ", 1)[1] if shot and " " in shot else ""
    return sum(bin(int(hexs[i:i + 2], 16)).count("1") for i in range(0, len(hexs), 2))


def main():
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    d.cmd("EYES", "OK eyes")
    st = d.status()
    check("firmware 0.9 or newer", tuple(int(x) for x in st.get("v", "0.0.0").split(".")) >= (0, 9, 0), st.get("v"))
    check("STATUS has night + phones, no default/loops", all(k in st for k in ("night", "nightfrom", "nightto", "nightnow", "phones"))
          and "default" not in st and "loops" not in st, sorted(st))

    # ---------- removed features ----------
    for c in ("AUTO", "NEXT", "DEFAULT eyes", "FILES", "UP x 10 0", "DELETE x", "PIN", "LOCK", "SET loops 3"):
        r = d.cmd(c, "OK")
        check(f"removed: {c!r} is refused", r is not None and r.startswith("ERR"), r)

    # ---------- touch to pair (Bluetooth simulated) ----------
    d.cmd("UNPAIR", "OK unpaired")
    d.cmd("BLESIM BYE", "OK bye")
    check("phones=0 after UNPAIR", d.status().get("phones") == "0")
    check("locked link: PING still answers", d.cmd("BLESIM PING", "PONG") == "PONG")
    r = d.cmd("BLESIM STATUS", "STATUS")
    check("locked link: STATUS refused", r is not None and r.startswith("ERR locked"), r)
    r = d.cmd("BLESIM WIFI x|y", "OK")
    check("locked link: WIFI refused", r is not None and r.startswith("ERR locked"), r)
    r = d.cmd("BLESIM AUTH 123456", "OK")
    check("old PIN app gets a clear message", r is not None and "too old" in r, r)
    r = d.cmd("BLESIM HELLO short", "OK")
    check("bad token refused", r == "ERR bad token", r)

    r = d.cmd("BLESIM HELLO " + TOK_A, "EVT pair=")
    check("new phone: robot asks for a touch", r == "EVT pair=wait", r)
    time.sleep(1)
    check("pair screen is showing", d.status().get("mode") == "pair")
    shot = d.cmd("SHOT", "SHOT")
    check("pair screen draws something", lit(shot) > 200, lit(shot))
    r = d.cmd("BLESIM HELLO " + TOK_B, "EVT")
    check("a second phone must wait its turn", r is not None and r.startswith("ERR busy"), r)
    d.send("HOLD")
    r = d.wait(lambda l: l.startswith("EVT pair="), 5)
    check("hold = refuse", r == "EVT pair=refused", r)
    r = d.cmd("BLESIM HELLO " + TOK_A, "EVT pair=")
    check("right after a refusal new requests wait", r is not None and r.startswith("ERR wait"), r)
    check("still locked after the refusal", (d.cmd("BLESIM STATUS", "STATUS") or "").startswith("ERR locked"))
    time.sleep(10.5)
    r = d.cmd("BLESIM HELLO " + TOK_A, "EVT pair=")
    check("asks again after the pause", r == "EVT pair=wait", r)
    time.sleep(0.8)
    d.send("TAP")
    r = d.wait(lambda l: l.startswith("EVT pair="), 5)
    check("tap = allow", r is not None and r.startswith("EVT pair=ok phones=1"), r)
    r = d.cmd("BLESIM STATUS", "STATUS")
    check("allowed phone can use the robot", r is not None and r.startswith("STATUS"), r)
    d.cmd("BLESIM BYE", "OK bye")
    r = d.cmd("BLESIM HELLO " + TOK_A, "OK auth")
    check("known phone reconnects with no touch", r == "OK auth", r)
    time.sleep(0.5)
    check("no pair screen for a known phone", d.status().get("mode") != "pair")
    d.cmd("BLESIM BYE", "OK bye")
    r = d.cmd("BLESIM HELLO " + TOK_B, "EVT pair=")
    check("unknown phone: asks", r == "EVT pair=wait", r)
    r = d.wait(lambda l: l.startswith("EVT pair="), 36)
    check("no touch for 30 s = refused", r == "EVT pair=refused", r)
    check("phones=1 (only the allowed one)", d.status().get("phones") == "1")
    d.cmd("UNPAIR", "OK unpaired")
    check("UNPAIR forgets every phone", d.status().get("phones") == "0")
    d.cmd("BLESIM BYE", "OK bye")

    # ---------- encrypted pairing (numeric comparison), simulated phone ----------
    if tuple(int(x) for x in st.get("v", "0.0.0").split(".")) >= (0, 10, 0):
        time.sleep(10.5)            # the refusal above makes new requests wait 10 s
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("BLESIM CONNECT", "OK connect")
        d.send("BLESIM HELLO " + TOK_B)
        r = d.wait(lambda l: l.startswith(("OK auth", "EVT pair=")), 1.5)
        check("HELLO waits while the phone is pairing", r is None, r)
        d.send("BLESIM SEC 42519")
        r = d.wait(lambda l: l.startswith("EVT pair="), 5)
        check("robot shows the number to compare", r == "EVT pair=confirm pin=042519", r)
        time.sleep(0.8)
        shot = d.cmd("SHOT", "SHOT")
        check("number screen drawn", lit(shot) > 300, lit(shot))
        d.send("TAP")
        got = [d.wait(lambda l: l.startswith(("EVT pair=", "EVT secure=", "OK auth")), 5) for _ in range(3)]
        check("tap = same number: confirmed, encrypted, unlocked",
              got[0] == "EVT pair=confirmed" and got[1] is not None and got[1].startswith("EVT secure=1") and "OK auth" in got[2:] + [d.wait(lambda l: l == "OK auth", 2)], got)
        check("STATUS secure=1 for this link", d.status().get("secure") == "1")
        r = d.cmd("BLESIM STATUS", "STATUS")
        check("paired phone can use the robot", r is not None and r.startswith("STATUS"), r)

        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("BLESIM CONNECT", "OK connect")
        d.send("BLESIM HELLO " + TOK_B)
        d.send("BLESIM SEC 111111")
        d.wait(lambda l: l.startswith("EVT pair=confirm"), 5)
        time.sleep(0.5)
        d.send("HOLD")
        r1 = d.wait(lambda l: l.startswith("EVT pair="), 5)
        r2 = d.wait(lambda l: l.startswith("EVT secure="), 5)
        r3 = d.wait(lambda l: l.startswith("EVT pair="), 5)
        check("hold = different number: refused, not encrypted", r1 == "EVT pair=refused" and r2 == "EVT secure=0", f"{r1} {r2}")
        check("then it falls back to touch-to-pair", r3 == "EVT pair=wait", r3)
        time.sleep(0.5)
        d.send("HOLD")
        d.wait(lambda l: l.startswith("EVT pair="), 5)
        check("still locked", (d.cmd("BLESIM STATUS", "STATUS") or "").startswith("ERR locked"))

        # a phone that ignores the pairing request: after ~12 s the known token still works
        time.sleep(10.5)            # pause after the refusal
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("BLESIM HELLO " + TOK_A, "EVT pair=")          # touch-pair TOK_A the old way
        time.sleep(0.6); d.send("TAP"); d.wait(lambda l: l == "OK auth", 5)
        phones_before = int(d.status().get("phones", -1))
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("BLESIM CONNECT", "OK connect")
        t0 = time.time()
        d.send("BLESIM HELLO " + TOK_A)
        r = d.wait(lambda l: l.startswith(("OK auth", "EVT secure=")), 20)
        r2 = d.wait(lambda l: l == "OK auth", 3) if r and r.startswith("EVT") else r
        check("no answer to the pairing request: known phone gets in after ~12 s", r == "EVT secure=none" and r2 == "OK auth" and 10 < time.time() - t0 < 16,
              f"{r} {r2} {time.time() - t0:.1f}s")
        # once a phone pairs with encryption, its plain token is retired
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("BLESIM CONNECT", "OK connect")
        d.send("BLESIM HELLO " + TOK_A)
        d.cmd("BLESIM SECDONE 1", "OK secdone")
        d.wait(lambda l: l == "OK auth", 5)
        check("encrypted pairing retires the phone's plain token", int(d.status().get("phones", -1)) == phones_before - 1, f"{phones_before} -> {d.status().get('phones')}")
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("UNPAIR", "OK unpaired")

    # ---------- QR code on the Info screen opens the app ----------
    try:
        import cv2
        import numpy as np
    except ImportError:
        cv2 = None
    d.cmd("EYES", "OK eyes")
    time.sleep(1)
    d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.3)
    for _ in range(3):
        d.send("TAP"); time.sleep(0.5)
    d.send("HOLD"); d.wait(lambda l: l.startswith("EVT menu_pick="), 5)
    time.sleep(0.8)
    shot = d.cmd("SHOT", "SHOT")
    if cv2 is not None and shot and shot.startswith("SHOT "):
        buf = bytes.fromhex(shot[5:])
        img = np.zeros((64, 128), np.uint8)
        for y in range(64):
            for x in range(128):
                if buf[(y // 8) * 128 + x] & (1 << (y % 8)):
                    img[y, x] = 255
        big = cv2.resize(img, None, fx=6, fy=6, interpolation=cv2.INTER_NEAREST)
        text = cv2.QRCodeDetector().detectAndDecode(big)[0]
        check("QR code on the robot's screen opens the app", text == "https://deepanker69.github.io/eye-anims/app/?qr", repr(text))
    else:
        print("      (skipped QR decode: pip install opencv-python-headless)")
    d.send("TAP")
    check("tap on Info shows the next page (internet link code)", d.wait(lambda l: l.startswith("EVT info="), 5) == "EVT info=link")
    d.cmd("EYES", "OK eyes")

    # ---------- night mode ----------
    t = d.cmd("TIME", "TIME")
    hour = int(t.split()[2].split(":")[0]) if t and t.startswith("TIME") else None
    check("clock synced (needed for night mode)", hour is not None, t)
    if hour is not None:
        d.cmd("SET sleep 30", "OK sleep")
        d.cmd("SET night 0", "OK night")
        d.cmd(f"SET nightfrom {hour}", "OK nightfrom")
        d.cmd(f"SET nightto {(hour + 1) % 24}", "OK nightto")
        r = d.cmd("SET night 1", "OK night")
        ev = d.wait(lambda l: l.startswith("EVT night="), 5)
        check("night starts when the hour is inside the window", ev == "EVT night=1", f"{r} {ev}")
        check("STATUS nightnow=1", d.status().get("nightnow") == "1")
        d.cmd("EYES", "OK eyes")
        ev = d.wait(lambda l: l == "EVT mode=sleep", 16)
        check("at night it falls asleep after ~10 s (setting is 30 s)", ev is not None, ev)
        d.send("TAP"); d.wait(lambda l: l == "EVT mode=awake", 5)
        d.cmd("SET night 0", "OK night")
        ev = d.wait(lambda l: l.startswith("EVT night="), 5)
        check("switching night mode off brightens right away", ev == "EVT night=0", ev)
        d.cmd(f"SET nightfrom {(hour + 2) % 24}", "OK nightfrom")
        d.cmd(f"SET nightto {(hour + 3) % 24}", "OK nightto")
        d.cmd("SET night 1", "OK night")
        time.sleep(1)
        check("outside the window: day", d.status().get("nightnow") == "0")
        d.cmd("SET nightfrom 23", "OK nightfrom"); d.cmd("SET nightto 7", "OK nightto")
        st = d.status()
        check("night mode back to 23-7, on", (st.get("night"), st.get("nightfrom"), st.get("nightto")) == ("1", "23", "7"), st)
        d.cmd("SET sleep 0", "OK sleep")

    # ---------- an animation from the app plays a while, then the eyes come back ----------
    r = d.cmd("PLAY happy", "OK play")
    check("PLAY happy accepted", r == "OK play happy", r)
    ev = d.wait(lambda l: l.startswith("EVT playing=happy"), 20)
    check("happy is playing (from the cloud)", ev is not None and "src=cloud" in ev, ev)
    t0 = time.time()
    ev = d.wait(lambda l: l.startswith("EVT playing=eyes"), 40)
    check("then the eyes come back by themselves", ev is not None, f"after {time.time() - t0:.0f} s")
    check("it played at least ~8 s", time.time() - t0 >= 7, f"{time.time() - t0:.1f} s")
    d.cmd("PLAY dizzy", "OK play")
    d.wait(lambda l: l.startswith("EVT playing=dizzy"), 20)
    time.sleep(1)
    d.send("TAP")
    ev = d.wait(lambda l: l.startswith("EVT playing=eyes"), 5)
    check("a tap during an animation = back to the eyes", ev is not None, ev)
    r = d.cmd("PLAY nothing_here", "OK")
    check("unknown animation refused", r is not None and r.startswith("ERR"), r)
    r = d.cmd("LIST", "LIST")
    check("test animations are gone from the list", r is not None and "test96" not in r and "test28" not in r, r)

    # ---------- menu: Eyes, Clock & Weather, Games, Info ----------
    d.cmd("MENU", "OK menu")
    d.wait(lambda l: l == "EVT mode=menu", 5)
    time.sleep(0.4)
    d.send("TAP")
    check("tap -> item 1", d.wait(lambda l: l.startswith("EVT menu="), 5) == "EVT menu=1")
    time.sleep(0.5)
    shot = d.cmd("SHOT", "SHOT")
    check("menu screen drawn", lit(shot) > 150, lit(shot))
    d.send("HOLD")
    check("hold picks Clock & Weather", d.wait(lambda l: l.startswith("EVT menu_pick="), 5) == "EVT menu_pick=1")
    ev = d.wait(lambda l: l.startswith("EVT mode=widget"), 5)
    check("the clock opens", ev == "EVT mode=widget:clock", ev)
    time.sleep(0.5)
    d.send("TAP")
    mode = None
    for _ in range(10):
        time.sleep(0.8)
        mode = d.status().get("mode")
        if mode == "widget:weather":
            break
    check("tap switches to the weather", mode == "widget:weather", mode)
    d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.3)
    for _ in range(3):
        d.send("TAP"); time.sleep(0.5)
    d.send("HOLD")
    check("item 3 is Info", d.wait(lambda l: l.startswith("EVT menu_pick="), 5) == "EVT menu_pick=3")
    time.sleep(0.5)
    shot = d.cmd("SHOT", "SHOT")
    check("info screen drawn", lit(shot) > 150, lit(shot))
    d.cmd("EYES", "OK eyes")

    # ---------- lists come from the cache right after a restart ----------
    if ESPTOOL.exists():
        d.s.close()
        subprocess.run([str(ESPTOOL), "--chip", "esp32c3", "--port", PORT, "--no-stub", "chip_id"], capture_output=True, timeout=60)
        st = {}
        for _ in range(40):
            time.sleep(0.5)
            try:
                d = Dev(PORT)
            except Exception:
                continue
            st = d.status()
            if st:
                break
        check("robot answers right after the restart", bool(st))
        check("lists known before they were downloaded again (cache)", int(st.get("anims", 0)) >= 20 and int(st.get("games", 0)) >= 1,
              f"wifi={st.get('wifi')} anims={st.get('anims')} games={st.get('games')} up={st.get('up')}")
        print(f"      (status {st.get('up')} s after boot, wifi={st.get('wifi')})")
        g = d.cmd("GAMES", "GAMES")
        check("cloud games listed right after boot", g is not None and ":cloud" in g, g)
        ok = d.wait(lambda l: l.startswith("EVT anims="), 40)
        check("fresh lists downloaded once Wi-Fi is up", ok is not None, ok)
    d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
