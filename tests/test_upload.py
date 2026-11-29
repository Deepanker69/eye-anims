"""
End-to-end test of "upload your own animation" over real Bluetooth LE.
Mirrors the web app: UP command -> chunks on the upload characteristic with an ACK window -> verify -> play.

  python tests/test_upload.py --pin 102608
"""
import asyncio
import os
import random
import re
import sys
import time
import zlib
from pathlib import Path

from bleak import BleakClient, BleakScanner

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import convert  # noqa: E402

SVC = "7e5a0001-eb0b-4a6e-9c1e-3d1f5c0e1a01"
RX = "7e5a0002-eb0b-4a6e-9c1e-3d1f5c0e1a01"
TX = "7e5a0003-eb0b-4a6e-9c1e-3d1f5c0e1a01"
UP = "7e5a0004-eb0b-4a6e-9c1e-3d1f5c0e1a01"
ROOT = Path(__file__).resolve().parent.parent
SECRETS = ROOT / "firmware" / "eye_cloud" / "secrets.h"
CHUNK, WINDOW = 160, 4096

passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS  {name}")
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


def kv(line):
    return dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|$)", line or ""))


class Link:
    def __init__(self, c):
        self.c = c
        self.buf = ""
        self.lines = []
        self.acked = 0

    def on_data(self, _, data):
        self.buf += data.decode(errors="replace")
        while "\n" in self.buf:
            line, self.buf = self.buf.split("\n", 1)
            line = line.strip()
            if not line:
                continue
            self.lines.append(line)
            if line.startswith("ACK "):
                self.acked = int(line.split()[1])
            elif not line.startswith("STATUS"):
                print("   <", line[:110])

    async def send(self, cmd):
        raw = (cmd + "\n").encode()
        for i in range(0, len(raw), 20):
            await self.c.write_gatt_char(RX, raw[i:i + 20], response=True)

    async def wait(self, prefix, timeout=8, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            for line in self.lines[since:]:
                if line.startswith(prefix):
                    return line
            await asyncio.sleep(0.05)
        return None

    async def ask(self, cmd, prefix, timeout=8):
        since = len(self.lines)
        await self.send(cmd)
        return await self.wait(prefix, timeout, since)

    async def upload(self, name, data, crc=None, send_bytes=None):
        """Returns (ok_line_or_None, err_line_or_None, seconds)."""
        crc = zlib.crc32(data) if crc is None else crc
        self.acked = 0
        since = len(self.lines)
        r = await self.ask(f"UP {name} {len(data)} {crc:08x}", "OK up ready", 6)
        if not r:
            err = next((l for l in self.lines[since:] if l.startswith("ERR")), None)
            return None, err, 0
        t0 = time.time()
        sent = 0
        total = len(data) if send_bytes is None else send_bytes
        while sent < total:
            while sent - self.acked >= WINDOW:
                await asyncio.sleep(0.01)
                if time.time() - t0 > 60:
                    return None, "stalled", time.time() - t0
            piece = data[sent:sent + CHUNK][: total - sent]
            await self.c.write_gatt_char(UP, piece, response=False)
            sent += len(piece)
        ok = await self.wait("EVT upload=ok", 15, since)
        err = None if ok else await self.wait("ERR", 1, since)
        return ok, err, time.time() - t0


async def main():
    pin = sys.argv[sys.argv.index("--pin") + 1]
    dev = await BleakScanner.find_device_by_filter(
        lambda d, ad: SVC in [u.lower() for u in (ad.service_uuids or [])], timeout=15)
    check("device found", dev is not None)
    if not dev:
        return 1
    async with BleakClient(dev) as client:
        link = Link(client)
        await client.start_notify(TX, link.on_data)
        await asyncio.sleep(0.5)
        await link.send("LOCK")
        await asyncio.sleep(0.6)

        # ---- locked ----
        check("UP refused while locked", await link.ask("UP x 100 0", "ERR locked"))
        check("AUTH", await link.ask("AUTH " + pin, "OK auth"))
        text = SECRETS.read_text()
        ssid = re.search(r'WIFI_SSID\s+"(.*)"', text).group(1)
        pw = re.search(r'WIFI_PASS\s+"(.*)"', text).group(1)
        st = kv(await link.ask("STATUS", "STATUS") or "")
        if st.get("wifi") != "1":
            await link.send(f"WIFI {ssid}|{pw}")
            check("Wi-Fi up", await link.wait("EVT wifi=ok", 40))
            await link.wait("EVT anims=", 20)
        await link.send("EYES")
        await asyncio.sleep(1)

        # ---- argument checks ----
        check("bad name rejected", await link.ask("UP bad/name 100 0", "ERR name"))
        check("name too long rejected", await link.ask("UP " + "a" * 21 + " 100 0", "ERR name"))
        check("size too small rejected", await link.ask("UP tiny 3 0", "ERR size"))
        check("size too big rejected", await link.ask("UP huge 999999999 0", "ERR size"))
        check("missing args rejected", await link.ask("UP onlyname", "ERR use"))
        check("FILES works", await link.ask("FILES", "FILES total="))
        check("DELETE unknown -> ERR", await link.ask("DELETE ghost", "ERR no such"))
        check("DELETE bad name -> ERR", await link.ask("DELETE ../x", "ERR bad name"))

        # ---- good upload: a real animation file (the one already on the cloud) ----
        data = (ROOT / "docs" / "anims" / "test28.anim").read_bytes()
        ok, err, secs = await link.upload("ut28", data)
        check("upload accepted + CRC verified", bool(ok), err)
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        check("FILES lists the new file with its size", f"ut28:{len(data)}" in fl.get("list", "").split(","), fl.get("list"))
        lst = await link.ask("LIST", "LIST")
        check("LIST includes the new animation", "ut28" in (lst or "").split(" ", 1)[-1].split(","), lst)
        check("PLAY the uploaded animation", await link.ask("PLAY ut28", "OK play"))
        playing = await link.wait("EVT playing=ut28", 8)
        check("plays from the board with the right frame count", bool(playing) and "frames=28" in playing and "src=board" in playing, playing)
        await asyncio.sleep(2)
        d = kv(await link.ask("STATUS", "STATUS") or "")
        check("mode shows the uploaded animation", d.get("mode") == "anim:ut28", d.get("mode"))

        # ---- overwrite the same name ----
        data2 = (ROOT / "docs" / "anims" / "test96.anim").read_bytes()
        ok, err, _ = await link.upload("ut28", data2)
        check("same name can be overwritten", bool(ok), err)
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        check("overwritten file has the new size", f"ut28:{len(data2)}" in fl.get("list", "").split(","), fl.get("list"))
        check("PLAY after overwrite", await link.ask("PLAY ut28", "OK play"))
        playing = await link.wait("EVT playing=ut28", 8)
        check("new content plays (96 frames)", bool(playing) and "frames=96" in playing, playing)

        # ---- corrupted upload must be refused ----
        ok, err, _ = await link.upload("badcrc", data, crc=zlib.crc32(data) ^ 1)
        check("wrong CRC refused", ok is None and err is not None and "crc" in err, err)
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        check("refused upload leaves no file", "badcrc" not in fl.get("list", ""), fl.get("list"))

        # ---- abort ----
        since = len(link.lines)
        await link.ask(f"UP part1 {len(data)} {zlib.crc32(data):08x}", "OK up ready")
        await client.write_gatt_char(UP, data[:300], response=False)
        check("UPABORT", await link.ask("UPABORT", "OK upload aborted"))
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        check("aborted upload leaves no file", "part1" not in fl.get("list", ""), fl.get("list"))

        # ---- stalled upload times out ----
        await link.ask(f"UP stall {len(data)} {zlib.crc32(data):08x}", "OK up ready")
        await client.write_gatt_char(UP, data[:100], response=False)
        check("stalled upload times out after ~10 s", bool(await link.wait("ERR upload timeout", 16)))

        # ---- big file: throughput + capacity (random bytes; never played) ----
        rnd = random.Random(7)
        big = b"ANIM" + bytes(rnd.getrandbits(8) for _ in range(150_000))
        ok, err, secs = await link.upload("big150k", big)
        check("150 KB upload verified", bool(ok), err)
        if ok:
            print(f"   150 KB took {secs:.1f} s = {len(big) / secs / 1024:.1f} KB/s")
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        used = int(fl.get("used", 0)); total = int(fl.get("total", 1))
        check("storage accounting sane", 0 < used < total, f"{used}/{total}")
        # too big for what is left?
        free = total - used
        r = await link.ask(f"UP toobig {min(399999, free + 50000)} 0", "ERR", 6)
        if free + 50000 <= 399999:
            check("upload larger than free space is refused", bool(r) and "no space" in r, r)
        else:
            print("   (skipping 'no space' check: plenty of room)")
            await link.ask("UPABORT", "OK upload aborted")

        # ---- cleanup + delete ----
        for n in ("big150k", "ut28"):
            check(f"DELETE {n}", await link.ask(f"DELETE {n}", "OK deleted"))
        await asyncio.sleep(4)
        fl = kv(await link.ask("FILES", "FILES total=") or "")
        check("files gone after delete", fl.get("list", "") == "", fl.get("list"))
        lst = await link.ask("LIST", "LIST")
        check("LIST no longer has the deleted animation", "ut28" not in (lst or ""), lst)

        # ---- disconnect mid-upload must not leave junk ----
        await link.ask(f"UP dropped {len(data)} {zlib.crc32(data):08x}", "OK up ready")
        await client.write_gatt_char(UP, data[:200], response=False)
        await link.send("EYES")
    await asyncio.sleep(3)
    async with BleakClient(dev) as c2:
        l2 = Link(c2)
        await c2.start_notify(TX, l2.on_data)
        await asyncio.sleep(0.5)
        await l2.ask("AUTH " + pin, "OK auth")
        fl = kv(await l2.ask("FILES", "FILES total=") or "")
        check("disconnect mid-upload leaves no file", "dropped" not in fl.get("list", ""), fl.get("list"))
        check("device still healthy after all that", bool(await l2.ask("PING", "PONG")))
        st = kv(await l2.ask("STATUS", "STATUS") or "")
        check("heap healthy (>90KB)", int(st.get("heap", 0)) > 90000, st.get("heap"))
    print(f"\n{passed} passed, {failed} failed")
    return 1 if failed else 0


sys.exit(asyncio.run(main()))
