"""
Over-the-air update test against the real board, driven over the USB cable.
Needs the board running firmware 0.4.0 (cable-flashed) and these published on GitHub Pages:
  firmware/manifest.json (0.4.1, the real release) and firmware/test/{badsig,badhash,badsize,old,crash}.json

  python tests/test_ota_serial.py [COM9]
"""
import re
import sys
import threading
import time

import serial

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
    def __init__(self):
        self.lines = []
        self.ser = None
        self.stop = False
        self.lock = threading.Lock()
        threading.Thread(target=self._reader, daemon=True).start()

    def _open(self):
        s = serial.Serial()
        s.port = PORT; s.baudrate = 115200; s.timeout = 0.1
        s.dtr = False; s.rts = False
        s.open()
        return s

    def _reader(self):
        buf = b""
        while not self.stop:
            try:
                if self.ser is None:
                    self.ser = self._open()
                data = self.ser.read(256)
                if data:
                    buf += data
                    while b"\n" in buf:
                        l, buf = buf.split(b"\n", 1)
                        l = l.decode(errors="replace").strip()
                        if l:
                            with self.lock:
                                self.lines.append(l)
                            if "ACK" not in l[:4]:
                                print("   <", l[:120])
            except Exception:
                try:
                    if self.ser:
                        self.ser.close()
                except Exception:
                    pass
                self.ser = None   # board rebooting: USB re-enumerates, keep retrying
                time.sleep(0.5)

    def send(self, cmd):
        for _ in range(60):
            try:
                if self.ser:
                    self.ser.write((cmd + "\n").encode())
                    return True
            except Exception:
                self.ser = None
            time.sleep(0.25)
        return False

    def mark(self):
        with self.lock:
            return len(self.lines)

    def wait(self, prefix, since=0, timeout=20, contains=None):
        t0 = time.time()
        while time.time() - t0 < timeout:
            with self.lock:
                for l in self.lines[since:]:
                    if l.startswith(prefix) and (contains is None or contains in l):
                        return l
            time.sleep(0.05)
        return None

    def ask(self, cmd, prefix, timeout=10):
        m = self.mark()
        self.send(cmd)
        return self.wait(prefix, m, timeout)

    def status(self, timeout=40):
        t0 = time.time()
        while time.time() - t0 < timeout:
            r = self.ask("STATUS", "STATUS v=", 4)
            if r:
                return dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|$)", r))
            time.sleep(1)
        return {}


d = Dev()
time.sleep(1.5)

# ---------------------------------------------------------------- baseline
d.send("SET autoupdate 0"); d.wait("OK autoupdate 0", 0, 8)
s = d.status()
check("board answers over the cable", bool(s))
check("running the cable-flashed 0.4.0", s.get("v") == "0.4.0", s.get("v"))
slot0 = s.get("part")
check("auto-update is off for the test", s.get("autoupdate") == "0", s.get("autoupdate"))
pin = (d.ask("PIN", "PIN ", 5) or "").split(" ")[-1]
check("PIN readable over the cable", pin.isdigit(), pin)

# ---------------------------------------------------------------- check only
r = d.ask("UPDATE CHECK", "UPDATE current=", 40)
check("CHECK sees the newer release 0.4.1", bool(r) and "available=0.4.1" in r and "newer=1" in r, r)
s = d.status()
check("CHECK changes nothing", s.get("v") == "0.4.0" and s.get("part") == slot0, str(s.get("v")) + " " + str(s.get("part")))

# ---------------------------------------------------------------- refusals
for path, expect in [("../secrets", "ERR bad manifest path"), ("/etc/passwd", "ERR bad manifest path"),
                     ("firmware/we ird.json", "ERR bad manifest path"), ("firmware/test/nope.json", "ERR ota manifest HTTP 404")]:
    m = d.mark(); d.send("UPDATE " + path)
    check(f"refuses {path!r}", bool(d.wait("ERR", m, 15)) and expect in (d.wait("ERR", m, 1) or ""), expect)

m = d.mark(); d.send("UPDATE firmware/test/old.json")
check("older version -> 'up to date', nothing installed", bool(d.wait("OK up to date", m, 20)))

m = d.mark(); d.send("UPDATE firmware/test/badsize.json")
r = d.wait("ERR ota", m, 30)
check("size that differs from the manifest is refused", bool(r) and "size differs" in r, r)

m = d.mark(); d.send("UPDATE firmware/test/badhash.json")
r = d.wait("ERR ota", m, 90)
check("wrong SHA-256 is refused after download", bool(r) and "hash mismatch" in r, r)

m = d.mark(); d.send("UPDATE firmware/test/badsig.json")
r = d.wait("ERR ota", m, 90)
check("forged signature is refused after download", bool(r) and "signature invalid" in r, r)

s = d.status()
check("after all refusals: still 0.4.0 in the same slot", s.get("v") == "0.4.0" and s.get("part") == slot0, str(s))

# ---------------------------------------------------------------- the real update
m = d.mark(); d.send("UPDATE")
check("UPDATE accepted", bool(d.wait("OK updating", m, 10)))
check("download starts", bool(d.wait("EVT ota=start", m, 30)))
check("progress is reported", bool(d.wait("EVT ota=progress pct=50", m, 120)))
done = d.wait("EVT ota=done", m, 120)
check("signature + hash verified, update installed", bool(done) and "0.4.1" in done, done)
t0 = time.time()
s = d.status(60)
print(f"   back up after reboot in {time.time() - t0:.0f} s")
check("rebooted into 0.4.1", s.get("v") == "0.4.1", s.get("v"))
check("running from the other slot", s.get("part") not in (None, slot0), f"{slot0} -> {s.get('part')}")
check("new firmware waits for confirmation (pending)", s.get("ota") == "pending", s.get("ota"))
check("settings survived (auto-update still off)", s.get("autoupdate") == "0")
check("Wi-Fi came back by itself", s.get("wifi") == "1" or bool(d.wait("EVT wifi=ok", 0, 30)))
pin2 = (d.ask("PIN", "PIN ", 5) or "").split(" ")[-1]
check("PIN survived the update", pin2 == pin, f"{pin} -> {pin2}")
check("stored animations survived", bool(d.ask("FILES", "FILES total=", 5)))
check("firmware confirms itself after 20 s (EVT ota=validated)", bool(d.wait("EVT ota=validated", 0, 45)))
s = d.status()
check("state is now valid", s.get("ota") == "valid", s.get("ota"))
slot1 = s.get("part")

# ---------------------------------------------------------------- rollback
m = d.mark(); d.send("UPDATE firmware/test/crash.json")
check("crash-test release installs (it is validly signed)", bool(d.wait("EVT ota=done", m, 150)))
saw_new = d.wait("EyeBot 0.4.2 ready", m, 60)
check("board boots the new (crashing) firmware", bool(saw_new), saw_new)
back = d.wait("EyeBot 0.4.1 ready", d.mark() - 1 if False else m, 120)
# the first 0.4.1 line after the 0.4.2 line proves the rollback
with d.lock:
    idx = next((i for i, l in enumerate(d.lines) if "EyeBot 0.4.2 ready" in l), None)
    rolled = idx is not None and any("EyeBot 0.4.1 ready" in l for l in d.lines[idx:])
t0 = time.time()
while not rolled and time.time() - t0 < 90:
    time.sleep(1)
    with d.lock:
        rolled = idx is not None and any("EyeBot 0.4.1 ready" in l for l in d.lines[idx:])
check("bootloader rolled back to 0.4.1 after the crash", rolled)
time.sleep(4)
s = d.status(40)
check("running 0.4.1 again, in the previous slot", s.get("v") == "0.4.1" and s.get("part") == slot1, str(s.get("v")) + " " + str(s.get("part")))
up1 = int(s.get("up", 0))
time.sleep(25)
s2 = d.status(20)
check("stable after rollback (no more reboots)", int(s2.get("up", 0)) > up1 + 20, f"{up1} -> {s2.get('up')}")
check("and it confirmed itself again", s2.get("ota") == "valid", s2.get("ota"))

d.send("SET autoupdate 1")
check("auto-update turned back on", bool(d.wait("OK autoupdate 1", 0, 8)))
d.stop = True
print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
