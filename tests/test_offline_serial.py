"""
Offline behaviour on the real robot (USB cable): with Wi-Fi unavailable the robot must still be alive - the
built-in eyes run, built-in games work, cloud games politely refuse - and it must come back online by itself.
The test makes Wi-Fi fail by saving a wrong password, then restores the real one from tests/test_settings.json.

  python tests/test_offline_serial.py COM9
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
from local_settings import wifi_creds  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"


def main():
    ssid, pw = wifi_creds()
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    try:
        check("wrong Wi-Fi password accepted for the test", (d.cmd(f"WIFI {ssid}|wrong-password-for-test", "OK wifi") or "").startswith("OK wifi"))
        ev = d.wait(lambda l: l.startswith("EVT wifi=fail"), 40)
        check("robot reports the Wi-Fi failure", ev is not None)
        ev = d.wait(lambda l: l.startswith("EVT playing=eyes"), 15)
        check("offline: the built-in eyes start anyway", ev is not None, ev)
        time.sleep(2)
        st = d.status()
        check("offline: mode is anim:eyes and wifi=0", st.get("mode") == "anim:eyes" and st.get("wifi") == "0", st)
        check("offline: cloud game refused with a clear reason", (d.cmd("GAME stack", "ERR") or "").endswith("needs Wi-Fi"))
        g = d.cmd("GAMES", "GAMES")
        check("offline: cloud games still listed (cached list)", g is not None and ":cloud" in g, g)
        check("offline: animation refused with a clear reason", (d.cmd("PLAY happy", "OK") or "") == "ERR animations need Wi-Fi")
        check("offline: built-in game still starts", d.cmd("GAME flappy", "OK game") == "OK game flappy")
        time.sleep(1.5)
        check("offline: playing Flappy", d.status().get("mode") == "game:flappy")
        d.cmd("EXIT", "OK exit")
        time.sleep(2)
        check("offline: back to the eyes after the game", d.status().get("mode") == "anim:eyes")
        check("offline: robot still answers after 40 s offline", d.cmd("PING", "PONG", 3) == "PONG")
    finally:
        d.cmd(f"WIFI {ssid}|{pw}", "OK wifi")
        ok = d.wait(lambda l: l.startswith("EVT wifi=ok"), 60)
        check("real Wi-Fi restored and connected", ok is not None, ok)
        time.sleep(5)
        d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
