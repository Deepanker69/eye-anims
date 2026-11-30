"""
End-to-end test over real Bluetooth LE against the flashed board.
Uses the same service, chunking and commands as the phone app.

  python tests/test_ble.py --port COM9   # full run; the test phone is allowed over the USB cable first
  python tests/test_ble.py               # without the cable: touch the robot when it says "New phone!"
  python tests/test_ble.py --no-wifi     # skip the Wi-Fi/animation part
Wi-Fi for the test comes from tests/test_settings.json (see local_settings.py).
"""
import asyncio
import re
import sys
import time
from pathlib import Path

from bleak import BleakClient, BleakScanner

SVC = "7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01"
RX = "7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01"
TX = "7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01"
TOKEN = "b1e7e57b1e7e57b1e7e57b1e7e57b1e7"   # this test's "phone"
sys.path.insert(0, str(Path(__file__).resolve().parent))

passed, failed = 0, 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS  {name}")
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


class Link:
    def __init__(self, client):
        self.c = client
        self.buf = ""
        self.lines = []

    def on_data(self, _, data):
        self.buf += data.decode(errors="replace")
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            line = line.strip()
            if line:
                self.lines.append(line)
                print("   <", line)

    async def send(self, cmd):
        print("   >", re.sub(r"(WIFI [^|]*\|).*", r"\1****", cmd))
        raw = (cmd + "\n").encode()
        for i in range(0, len(raw), 20):  # 20-byte chunks, like the web app
            await self.c.write_gatt_char(RX, raw[i:i + 20], response=True)

    async def wait(self, prefix, timeout=8, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            for line in self.lines[since:]:
                if line.startswith(prefix):
                    return line
            await asyncio.sleep(0.1)
        return None

    async def ask(self, cmd, prefix, timeout=8):
        since = len(self.lines)
        await self.send(cmd)
        return await self.wait(prefix, timeout, since)


def kv(line):
    return dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|$)", line))


async def main():
    no_wifi = "--no-wifi" in sys.argv
    port = sys.argv[sys.argv.index("--port") + 1] if "--port" in sys.argv else None
    if port:   # allow the test token over the trusted cable: simulated Bluetooth HELLO + a TAP
        import serial
        s = serial.Serial(port, 115200, timeout=0.3)
        for c in ("BLESIM BYE", "BLESIM HELLO " + TOKEN, "TAP", "BLESIM BYE"):
            s.write((c + "\n").encode()); time.sleep(1.0)
        s.close()
    print("Scanning for EyeBot...")
    seen = {}

    def match(d, ad):
        ok = SVC in [u.lower() for u in (ad.service_uuids or [])]
        if ok:
            seen["name"] = ad.local_name or d.name
        return ok

    dev = await BleakScanner.find_device_by_filter(match, timeout=15)
    check("device advertises the EyeBot service", dev is not None)
    if not dev:
        return
    print("   found", dev.address)

    async with BleakClient(dev) as client:
        link = Link(client)
        await client.start_notify(TX, link.on_data)
        await asyncio.sleep(0.5)

        gap_name = bytes(await client.read_gatt_char("00002a00-0000-1000-8000-00805f9b34fb")).decode(errors="replace")
        check("device name (GAP) starts with EyeBot", gap_name.startswith("EyeBot"), gap_name)
        check("PING -> PONG (allowed while locked)", await link.ask("PING", "PONG"))

        # ---- touch to pair ----
        check("locked: STATUS refused before HELLO", await link.ask("STATUS", "ERR locked"))
        check("locked: WIFI refused before HELLO", await link.ask("WIFI x|y", "ERR locked"))
        check("locked: GAME refused before HELLO", await link.ask("GAME flappy", "ERR locked"))
        check("serial-only test hook refused over Bluetooth", await link.ask("BLESIM PING", "ERR"))
        r = await link.ask("HELLO " + TOKEN, "OK auth", 3)
        if not r:
            print("   >>> touch the robot now to allow this test phone")
            r = await link.wait("OK auth", 35)
        check("test phone allowed (HELLO)", bool(r))

        st = await link.ask("STATUS", "STATUS")
        check("STATUS reply", st is not None)
        d = kv(st or "")
        check("firmware 0.9 or newer", tuple(int(x) for x in d.get("v", "0.0.0").split(".")) >= (0, 9, 0), d.get("v"))
        check("touch sensor pin reads idle (0)", d.get("touch") == "0", d.get("touch"))
        print("   initial mode:", d.get("mode"), "wifi:", d.get("wifi"))

        check("unknown command -> ERR", await link.ask("FLY", "ERR"))
        check("bad GAME arg -> ERR", await link.ask("GAME chess", "ERR"))
        check("bad WIFI format -> ERR", await link.ask("WIFI nopipe", "ERR"))
        check("HELP lists commands", await link.ask("HELP", "CMDS"))

        # ---- settings ----
        check("SET brightness 80", await link.ask("SET brightness 80", "OK brightness 80"))
        check("SET brightness clamps to 255", await link.ask("SET brightness 999", "OK brightness 255"))
        check("SET flip 1", await link.ask("SET flip 1", "OK flip 1"))
        check("SET nightfrom clamps to 23", await link.ask("SET nightfrom 99", "OK nightfrom 23"))
        check("SET unknown key -> ERR", await link.ask("SET volume 5", "ERR"))
        check("SET without value -> ERR", await link.ask("SET flip", "ERR"))
        await link.send("SET brightness 120")
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("STATUS reflects settings", d.get("bright") == "120" and d.get("flip") == "1" and d.get("nightfrom") == "23", str(d))
        await link.send("SET flip 0")
        await link.send("SET brightness 255")

        # ---- Flappy ----
        check("GAME flappy accepted", await link.ask("GAME flappy", "OK game flappy"))
        await asyncio.sleep(1.0)
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("mode is game:flappy", d.get("mode") == "game:flappy", d.get("mode"))
        await link.send("TAP")  # start
        for _ in range(3):
            await asyncio.sleep(0.45)
            await link.send("TAP")  # flap
        over = await link.wait("EVT game_over", 15)
        check("flappy ends with game_over + score", bool(over) and "score=" in over, over)
        since = len(link.lines)
        await asyncio.sleep(1.0)
        await link.send("TAP")  # retry (after 600 ms lockout)
        await asyncio.sleep(0.8)
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("TAP on game-over restarts flappy", d.get("mode") == "game:flappy", d.get("mode"))
        check("EXIT leaves the game", await link.ask("EXIT", "OK exit"))
        await asyncio.sleep(1.0)
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("mode leaves game after EXIT", not d.get("mode", "").startswith("game"), d.get("mode"))

        # ---- Dino ----
        check("GAME dino accepted", await link.ask("GAME dino", "OK game dino"))
        await asyncio.sleep(1.0)
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("mode is game:dino", d.get("mode") == "game:dino", d.get("mode"))
        await link.send("TAP")  # start; never jump again so it must die
        over = await link.wait("EVT game_over", 20)
        check("dino ends with game_over + score", bool(over) and "score=" in over, over)
        await link.send("EXIT")
        await asyncio.sleep(1.0)

        if not no_wifi:
            from local_settings import wifi_creds
            ssid, pw = wifi_creds()
            since = len(link.lines)
            await link.send(f"WIFI {ssid}|{pw}")
            ok = await link.wait("EVT wifi=ok", 40, since)
            check("Wi-Fi provisioned over BLE and connected", bool(ok), "no EVT wifi=ok")
            check("animation list downloaded", bool(await link.wait("EVT anims=", 20, since)))
            await asyncio.sleep(1.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("STATUS shows wifi=1 and an IP", d.get("wifi") == "1" and d.get("ip", "-") != "-", str(d))
            check("STATUS has the right ssid", d.get("ssid") == ssid, d.get("ssid"))
            lst = await link.ask("LIST", "LIST")
            names = (lst or "")[5:].split(",")
            check("LIST returns animations", len(names) >= 1 and names[0] != "", lst)
            if "happy" in names:
                check("PLAY happy accepted", await link.ask("PLAY happy", "OK play"))
                await asyncio.sleep(3.0)
                d = kv(await link.ask("STATUS", "STATUS") or "")
                check("now playing happy", d.get("mode") == "anim:happy", d.get("mode"))
            check("PLAY unknown -> ERR", await link.ask("PLAY nothing_here", "ERR"))
            # ---- clock + weather widgets ----
            check("LOC bad format -> ERR", await link.ask("LOC abc", "ERR"))
            check("LOC out of range -> ERR", await link.ask("LOC 95,10,Nowhere", "ERR"))
            check("LOC New Delhi", await link.ask("LOC 28.6139,77.2090,New Delhi", "OK loc New Delhi"))
            wl = await link.ask("WEATHER", "WEATHER", 20)
            check("WEATHER fetched from Open-Meteo", wl is not None, "no reply")
            w = kv(wl or "")
            try:
                temp, hi, lo = float(w["temp"]), float(w["hi"]), float(w["lo"])
                sane = -60 < temp < 60 and lo <= hi + 0.1 and 0 <= int(w["code"]) <= 99 and 0 <= int(w["hum"]) <= 100
            except Exception:
                sane = False
            check("weather values are sane", sane, wl)
            check("weather city matches", w.get("city") == "New Delhi", w.get("city"))
            tl = await link.ask("TIME", "TIME", 15)
            if tl is None:
                await asyncio.sleep(4)
                tl = await link.ask("TIME", "TIME", 8)
            check("time synced from the internet", bool(tl) and kv(tl).get("tz") == "19800" and tl.split()[1] >= "2025", tl)
            check("LOC New York", await link.ask("LOC 40.7128,-74.0060,New York", "OK loc New York"))
            wl = await link.ask("WEATHER", "WEATHER", 20)
            check("weather for the new city", bool(wl) and kv(wl).get("city") == "New York", wl)
            tl = await link.ask("TIME", "TIME", 15)
            check("timezone follows the city (New York = UTC-5/-4)", bool(tl) and kv(tl).get("tz") in ("-18000", "-14400"), tl)
            check("LOC back to New Delhi", await link.ask("LOC 28.6139,77.2090,New Delhi", "OK loc New Delhi"))
            await link.ask("WEATHER", "WEATHER", 20)
            check("SHOW bad arg -> ERR", await link.ask("SHOW moon", "ERR"))
            check("SHOW clock accepted", await link.ask("SHOW clock", "OK show clock"))
            await asyncio.sleep(2.5)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("mode is widget:clock", d.get("mode") == "widget:clock", d.get("mode"))
            await link.send("TAP")
            await asyncio.sleep(1.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("tap switches clock -> weather", d.get("mode") == "widget:weather", d.get("mode"))
            await link.send("TAP")
            await asyncio.sleep(1.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("tap switches weather -> clock", d.get("mode") == "widget:clock", d.get("mode"))
            # menu: Clock is item 2, Weather is item 3
            await link.send("MENU")
            await asyncio.sleep(0.8)
            await link.send("TAP"); await asyncio.sleep(0.3)
            await link.send("TAP"); await asyncio.sleep(0.3)
            await link.send("TAP"); await asyncio.sleep(0.3)
            check("menu pick Weather", await link.ask("HOLD", "EVT menu_pick=3"))
            await asyncio.sleep(1.5)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("weather widget started from the menu", d.get("mode") == "widget:weather", d.get("mode"))
            # menu that times out must return to the widget
            await link.send("MENU")
            await asyncio.sleep(10.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("closing the menu returns to the widget", d.get("mode") == "widget:weather", d.get("mode"))
            # a game ends back on the eyes, not the widget
            await link.send("GAME dino")
            await asyncio.sleep(1.0)
            await link.send("EXIT")
            await asyncio.sleep(3.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("after a game: eyes, not the widget", d.get("mode", "").startswith("anim:"), d.get("mode"))
            await link.send("SHOW clock")
            await asyncio.sleep(2.0)
            check("PLAY leaves the widget", await link.ask("PLAY love", "OK play"))
            await asyncio.sleep(3.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("animation plays after widget", d.get("mode") == "anim:love", d.get("mode"))
            await asyncio.sleep(12.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("then the eyes come back by themselves", d.get("mode") == "anim:eyes", d.get("mode"))

            check("EYES accepted", await link.ask("EYES", "OK eyes"))
            await asyncio.sleep(2.0)
            await link.send("TAP")   # a tap goes to the face (it gets happy), the eyes stay
            await asyncio.sleep(2.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("tap keeps the eyes", d.get("mode") == "anim:eyes", d.get("mode"))
            # menu: Eyes, Clock & Weather, Games, Info. In the games list Dino is item 1 (Flappy, Dino, cloud..., Back)
            await link.send("MENU")
            await asyncio.sleep(0.8)
            for _ in range(2):
                await link.send("TAP")
                await asyncio.sleep(0.3)
            check("menu pick Games", await link.ask("HOLD", "EVT menu_pick=2"))
            await asyncio.sleep(0.8)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("games list open", d.get("mode") == "menu:games", d.get("mode"))
            await link.send("TAP")
            await asyncio.sleep(0.3)
            check("games list pick Dino", await link.ask("HOLD", "EVT menu_pick=1"))
            await asyncio.sleep(1.5)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("Dino started from the menu", d.get("mode") == "game:dino", d.get("mode"))
            # a normal HOLD during play must not quit the game
            await link.send("HOLD")
            await asyncio.sleep(1.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("normal hold does not quit the game", d.get("mode") == "game:dino", d.get("mode"))
            await link.send("EXIT")
            await asyncio.sleep(3.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("after a game the eyes come back", d.get("mode") == "anim:eyes", d.get("mode"))
            # menu times out by itself
            await link.send("MENU")
            await asyncio.sleep(10.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("menu closes itself after ~8s", d.get("mode") != "menu", d.get("mode"))
            check("removed command NEXT refused", await link.ask("NEXT", "ERR"))
            # a game while online, then back to animations
            await link.send("GAME dino")
            await asyncio.sleep(1.0)
            await link.send("EXIT")
            await asyncio.sleep(3.0)
            d = kv(await link.ask("STATUS", "STATUS") or "")
            check("back to animations after a game", d.get("mode", "").startswith("anim"), d.get("mode"))
            check("heap healthy (>100KB free)", int(d.get("heap", 0)) > 100000, d.get("heap"))

        await client.stop_notify(TX)

    # ---- reconnect ----
    await asyncio.sleep(2)
    async with BleakClient(dev) as client2:
        link2 = Link(client2)
        await client2.start_notify(TX, link2.on_data)
        await asyncio.sleep(0.5)
        check("reconnect works (PING -> PONG)", await link2.ask("PING", "PONG"))
        check("reconnect: known phone allowed with no touch", await link2.ask("HELLO " + TOKEN, "OK auth", 4))
        d = kv(await link2.ask("STATUS", "STATUS") or "")
        check("reconnect: still same uptime clock (no reboot)", int(d.get("up", 0)) > 20, d.get("up"))

    print(f"\n{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


asyncio.run(main())
