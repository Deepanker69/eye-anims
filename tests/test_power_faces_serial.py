"""
Power modes and built-in faces on the real robot (firmware >= 0.14.0, USB cable, Wi-Fi up). Battery power is
simulated with POWERSIM (the robot has no battery yet); a finger with TAP / HOLD.

  python tests/test_power_faces_serial.py COM9
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"


def lit(shot):
    h = shot.split(" ", 1)[1] if shot and " " in shot else ""
    return sum(bin(int(h[i:i + 2], 16)).count("1") for i in range(0, len(h), 2))


def main():
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    d.cmd("POWERSIM usb", "OK powersim")
    d.cmd("SET pmode balanced", "OK pmode")
    d.cmd("EYES", "OK eyes")
    try:
        st = d.status()
        check("on USB: Full mode at 160 MHz", (st.get("power"), st.get("emode"), st.get("mhz")) == ("usb", "0", "160"), st)
        check("defaults: Balanced on battery, both radios on", st.get("pmode") == "1" and st.get("wifion") == "1" and st.get("bleon") == "1", st)

        d.send("POWERSIM bat")
        ev = d.wait(lambda l: l.startswith("EVT power="), 5)
        check("unplugged: Balanced, 80 MHz", ev == "EVT power=battery mode=1 mhz=80", ev)
        time.sleep(2)
        shots = []
        for _ in range(6):
            shots.append(d.cmd("SHOT", "SHOT")); time.sleep(0.6)
        check("eyes still animate at 80 MHz", lit(shots[0]) > 300 and len(set(shots)) > 1, [lit(x) for x in shots])
        check("internet link still online at 80 MHz", d.status().get("cloud") == "2")

        d.cmd("GAME flappy", "OK game")
        time.sleep(1.5)
        check("games get 160 MHz on battery", d.status().get("mhz") == "160")
        d.cmd("EXIT", "OK exit")
        time.sleep(2)
        check("back to 80 MHz after the game", d.status().get("mhz") == "80")

        d.cmd("SET pmode saver", "OK pmode")
        d.cmd("SET rest 1", "OK rest")
        d.cmd("SET sleep 5", "OK sleep")
        check("Saver mode in effect", d.status().get("emode") == "2")
        ev = d.wait(lambda l: l == "EVT mode=sleep", 20)
        check("falls asleep", ev is not None)
        ev = d.wait(lambda l: l == "EVT rest=1", 80)
        check("Saver: deep rest (screen off) after 1 min asleep", ev is not None)
        shot = d.cmd("SHOT", "SHOT")
        check("STATUS resting=1", d.status().get("resting") == "1")
        d.send("TAP")
        ev = d.wait(lambda l: l == "EVT rest=0", 5)
        check("a touch wakes it from deep rest at once", ev is not None)
        d.cmd("SET sleep 0", "OK sleep")
        d.cmd("SET rest 10", "OK rest")

        d.send("POWERSIM usb")
        ev = d.wait(lambda l: l.startswith("EVT power="), 5)
        check("plugged in again: Full, 160 MHz", ev == "EVT power=usb mode=0 mhz=160", ev)

        # Wi-Fi off / on
        d.cmd("SET wifi 0", "OK wifi")
        time.sleep(2)
        st = d.status()
        check("Wi-Fi switched off", st.get("wifion") == "0" and st.get("wifi") == "0", st)
        r = d.cmd("GAME stack", "OK")
        check("cloud games refuse politely without Wi-Fi", r is not None and r.startswith("ERR"), r)
        check("built-in game still works", d.cmd("GAME dino", "OK game") == "OK game dino")
        d.cmd("EXIT", "OK exit")
        time.sleep(1)
        d.send("SET wifi 1")
        ev = d.wait(lambda l: l.startswith("EVT wifi=ok"), 60)
        check("Wi-Fi switched on again reconnects", ev is not None, ev)

        # no lock-out: with Bluetooth off, a phone cannot switch Wi-Fi off too
        d.cmd("SET ble 0", "OK ble")
        check("Bluetooth off", d.status().get("bleon") == "0")
        d.cmd("BLESIM BYE", "OK bye"); d.cmd("BLESIM CONNECT", "OK connect"); d.cmd("BLESIM SECDONE 1", "OK secdone")
        time.sleep(0.5)
        r = d.cmd("BLESIM SET wifi 0", "OK")
        check("a phone cannot switch off the last radio", r is not None and r.startswith("ERR") and "lock you out" in r, r)
        d.cmd("BLESIM BYE", "OK bye")
        d.cmd("SET ble 1", "OK ble")
        check("Bluetooth back on", d.status().get("bleon") == "1")

        # faces
        for fid in ("cute", "visor", "eyes"):
            check(f"FACE {fid}", d.cmd(f"FACE {fid}", "OK face") == f"OK face {fid}")
            time.sleep(1.5)
            shot = d.cmd("SHOT", "SHOT")
            st = d.status() or d.status()
            check(f"{fid} face draws", st.get("face") == fid and lit(shot) > 200, f"{st.get('face')} {lit(shot)}")
        r = d.cmd("FACE nope", "OK")
        check("unknown face refused with the list", r is not None and r.startswith("ERR faces: eyes cute visor"), r)
        d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.4)
        d.send("HOLD")
        check("menu Eyes opens the face chooser", d.wait(lambda l: l == "EVT mode=menu:eyes", 5) is not None)
        time.sleep(0.4); d.send("TAP"); time.sleep(0.5); d.send("HOLD")
        check("pick Cute on the robot", d.wait(lambda l: l.startswith("EVT face="), 5) == "EVT face=cute")
        time.sleep(2)
        d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.4)
        for _ in range(5):
            d.send("TAP"); time.sleep(0.45)
        d.send("HOLD")
        check("menu item 6 is Power", d.wait(lambda l: l == "EVT mode=menu:power", 5) is not None)
        time.sleep(0.4); d.send("TAP"); time.sleep(0.5); d.send("TAP"); time.sleep(0.5); d.send("HOLD")
        check("pick Saver on the robot", d.wait(lambda l: l.startswith("EVT pmode="), 5) == "EVT pmode=2")
    finally:
        for c, w in (("POWERSIM real", "OK powersim"), ("SET pmode balanced", "OK pmode"), ("SET rest 10", "OK rest"), ("SET wifi 1", "OK wifi"),
                     ("SET ble 1", "OK ble"), ("FACE eyes", "OK face"), ("SET sleep 30", "OK sleep")):
            d.cmd(c, w)
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
