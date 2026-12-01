"""
Several saved Wi-Fi networks on the real robot (firmware >= 0.12.0, USB cable, real Wi-Fi in tests/test_settings.json):
up to 3 are kept (newest first, the oldest dropped), and the robot joins whichever saved network is in range, also
after a restart when the newest saved one is not around. "Ghost" networks that do not exist stand in for a phone
hotspot that is switched off. The real network is restored at the end.

  python tests/test_wifi_nets_serial.py COM9
"""
import os
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
from local_settings import wifi_creds, extra_networks  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
ESPTOOL = Path(os.environ.get("LOCALAPPDATA", "")) / "Arduino15/packages/esp32/tools/esptool_py/4.6/esptool.exe"


def nets(d):
    r = d.cmd("NETS", "NETS")
    return r.split("list=", 1)[1].split("|") if r and "list=" in r and r.split("list=", 1)[1] else []


def online(d, timeout=60):
    ev = d.wait(lambda l: l.startswith("EVT wifi=ok"), timeout)
    return ev


def main():
    ssid, pw = wifi_creds()
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    extras = extra_networks()             # e.g. the phone hotspot: forgotten for the test, put back afterwards
    for x, _ in extras:
        d.cmd(f"FORGET {x}", "OK")
    if nets(d) != [ssid]:
        d.send(f"WIFI {ssid}|{pw}"); online(d)
    try:
        check("starts with the real network saved", nets(d)[:1] == [ssid], nets(d))
        d.send("WIFI GhostHotspot1|password1")
        ev = online(d)
        check("a new network that is not around: robot goes back to the real one", ev is not None, ev)
        check("two networks saved, newest first", nets(d) == ["GhostHotspot1", ssid], nets(d))
        st = d.status()
        check("connected to the real one", st.get("wifi") == "1" and st.get("ssid") == ssid and st.get("nets") == "2", st)

        d.send("WIFI GhostHotspot2|password2"); online(d)
        check("three networks saved", nets(d) == ["GhostHotspot2", "GhostHotspot1", ssid], nets(d))

        # restart with the real network saved LAST: it must still be found
        if ESPTOOL.exists():
            d.s.close()
            subprocess.run([str(ESPTOOL), "--chip", "esp32c3", "--port", PORT, "--no-stub", "chip_id"], capture_output=True, timeout=60)
            time.sleep(2)
            for _ in range(30):
                try:
                    d = Dev(PORT)
                    break
                except Exception:
                    time.sleep(1)
            t0 = time.time()
            st = {}
            while time.time() - t0 < 60:
                st = d.status()
                if st.get("wifi") == "1":
                    break
                time.sleep(2)
            check("after a restart it joins the saved network that is in range (the oldest of 3)", st.get("wifi") == "1" and st.get("ssid") == ssid,
                  f"{st.get('wifi')} {st.get('ssid')} after {time.time() - t0:.0f} s")
            print(f"      online {time.time() - t0:.0f} s after the restart")

        d.send(f"WIFI {ssid}|{pw}"); online(d)
        check("saving a known network again moves it to the front (no duplicate)", nets(d) == [ssid, "GhostHotspot2", "GhostHotspot1"], nets(d))
        d.send("WIFI GhostHotspot3|password3"); online(d)
        check("a 4th network drops the oldest", nets(d) == ["GhostHotspot3", ssid, "GhostHotspot2"], nets(d))
        r = d.cmd("FORGET NoSuchNet", "OK")
        check("forgetting an unknown network is refused", r is not None and r.startswith("ERR"), r)
        r = d.cmd("FORGET GhostHotspot3", "OK wifi forgotten")
        check("forget one network", r == "OK wifi forgotten GhostHotspot3" and nets(d) == [ssid, "GhostHotspot2"], f"{r} {nets(d)}")
        time.sleep(3)
        check("forgetting another network keeps the connection", d.status().get("wifi") == "1")
    finally:
        for g in ("GhostHotspot1", "GhostHotspot2", "GhostHotspot3"):
            d.cmd(f"FORGET {g}", "OK")
        for x, xp in extras:                  # put the extra networks back, the real one stays newest
            d.send(f"WIFI {x}|{xp}"); online(d)
        d.send(f"WIFI {ssid}|{pw}"); online(d)
        want = [ssid] + [x for x, _ in reversed(extras)][:2]
        check("cleaned up: the saved networks are as before", nets(d) == want, f"{nets(d)} vs {want}")
        time.sleep(3)
        check("and the robot is online", d.status().get("wifi") == "1")
        d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
