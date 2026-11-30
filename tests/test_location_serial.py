"""
Location on the real robot (USB cable, Wi-Fi up): automatic city from the internet address (LOC AUTO),
a GPS position from the phone (LOC ...,gps), a city picked by hand, and the weather following the location.

  python tests/test_location_serial.py COM9 [lat,lon,name to leave it on]   (default: Jaipur)
"""
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
FINAL = sys.argv[2] if len(sys.argv) > 2 else "26.9124,75.7873,Jaipur"


def main():
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    st = d.status()
    check("STATUS reports where the location came from", "locsrc" in st, st.get("locsrc"))
    check("bad LOC refused", (d.cmd("LOC 95,0,Nowhere", "ERR") or "").startswith("ERR"))

    # automatic: from the internet address
    check("LOC AUTO accepted", d.cmd("LOC AUTO", "OK loc") == "OK loc auto")
    ev = d.wait(lambda l: l.startswith("EVT loc="), 40)
    check("robot found a city by itself", ev is not None and ev.startswith("EVT loc=auto city="), ev)
    auto_city = ev.split("city=", 1)[1] if ev and "city=" in ev else ""
    print(f"      internet-address guess: {auto_city}")
    time.sleep(1)
    st = d.status()
    check("auto: locsrc=ip and the city is used", st.get("locsrc") == "ip" and st.get("city") == auto_city, st)
    w = d.cmd("WEATHER", "WEATHER", 25)
    check("weather follows the auto city", w is not None and w.startswith("WEATHER") and f"city={auto_city}" in w, w)

    # phone GPS
    r = d.cmd("LOC 26.9124,75.7873,Jaipur,gps", "OK loc")
    check("GPS location accepted with its source", r == "OK loc Jaipur src=gps", r)
    st = d.status()
    check("gps: locsrc=gps, city Jaipur", st.get("locsrc") == "gps" and st.get("city") == "Jaipur", st)
    w = d.cmd("WEATHER", "WEATHER", 25)
    check("weather for Jaipur", w is not None and "city=Jaipur" in w, w)

    # picked by hand (what the app's city search sends); also leaves the robot on the owner's city
    r = d.cmd(f"LOC {FINAL}", "OK loc")
    name = FINAL.split(",", 2)[2]
    check("city picked by hand accepted as manual", r == f"OK loc {name} src=manual", r)
    st = d.status()
    check("manual: locsrc=manual", st.get("locsrc") == "manual" and st.get("city") == name, st)
    t = d.cmd("TIME", "TIME", 5)
    check("clock still synced with the right timezone (IST = 19800)", t is not None and "tz=19800" in t, t)
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
