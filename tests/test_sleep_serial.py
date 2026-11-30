"""
Tests the "fall asleep after no interaction" behaviour on the real board over the USB cable.
(TAP / HOLD / GAME ... typed on the serial port count exactly like a touch / phone command.)

  python tests/test_sleep_serial.py [COM9]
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
        self.lines, self.lock, self.stop = [], threading.Lock(), False
        s = serial.Serial()
        s.port = PORT; s.baudrate = 115200; s.timeout = 0.1; s.dtr = False; s.rts = False
        s.open()
        self.ser = s
        threading.Thread(target=self._rd, daemon=True).start()

    def _rd(self):
        buf = b""
        while not self.stop:
            d = self.ser.read(256)
            if d:
                buf += d
                while b"\n" in buf:
                    l, buf = buf.split(b"\n", 1)
                    l = l.decode(errors="replace").strip()
                    if l:
                        with self.lock:
                            self.lines.append(l)

    def send(self, c):
        self.ser.write((c + "\n").encode())

    def mark(self):
        with self.lock:
            return len(self.lines)

    def wait(self, prefix, since, timeout=10):
        t0 = time.time()
        while time.time() - t0 < timeout:
            with self.lock:
                for l in self.lines[since:]:
                    if l.startswith(prefix):
                        return l
            time.sleep(0.05)
        return None

    def status(self):
        m = self.mark(); self.send("STATUS")
        r = self.wait("STATUS v=", m, 6)
        return dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|$)", r or ""))

    def cmd(self, c, ok_prefix="OK", timeout=6):
        m = self.mark(); self.send(c)
        return self.wait(ok_prefix, m, timeout)


d = Dev()
time.sleep(1)
st = d.status()
check("board answers", bool(st))
check("firmware >= 0.6.1 (has the sleep screen)", tuple(int(x) for x in st.get("v", "0.0.0").split(".")) >= (0, 6, 1), st.get("v"))
check("default sleep delay is 30 s", st.get("sleep") == "30", st.get("sleep"))

# short delay so the test is quick
check("SET sleep 6", bool(d.cmd("SET sleep 6", "OK sleep 6")))
check("bad value is clamped, not crashing", bool(d.cmd("SET sleep 99999", "OK sleep 3600")))
check("SET sleep 6 again", bool(d.cmd("SET sleep 6", "OK sleep 6")))
d.cmd("EYES")
time.sleep(1.5)
st = d.status()
check("starts in the normal eyes", st.get("mode", "").startswith("anim"), st.get("mode"))
check("not asleep yet", st.get("asleep") == "0", st.get("asleep"))

# ---- background polling must NOT keep it awake ----
t0 = time.time()
m = d.mark()
while time.time() - t0 < 9:
    d.send("STATUS"); time.sleep(1.0)
ev = d.wait("EVT mode=sleep", m, 1)
check("falls asleep after the delay even while the app keeps polling STATUS", bool(ev))
st = d.status()
check("STATUS reports sleep mode", st.get("mode") == "sleep" and st.get("asleep") == "1", f"{st.get('mode')} {st.get('asleep')}")
time.sleep(8)
st = d.status()
check("stays asleep with no interaction (still polling)", st.get("mode") == "sleep", st.get("mode"))
for c in ("PING", "LIST", "FILES", "TIME", "HELP"):
    d.send(c); time.sleep(0.3)
check("passive commands do not wake it", d.status().get("mode") == "sleep")

# ---- a touch wakes it and does nothing else ----
m = d.mark(); d.send("TAP")
check("TAP wakes it (EVT mode=awake)", bool(d.wait("EVT mode=awake", m, 5)))
time.sleep(1.5)
st = d.status()
check("back to the eyes", st.get("mode", "").startswith("anim") and st.get("asleep") == "0", f"{st.get('mode')} {st.get('asleep')}")

# ---- a long hold while asleep wakes but must not open the menu ----
time.sleep(8)
check("falls asleep again", d.status().get("mode") == "sleep")
m = d.mark(); d.send("HOLD")
check("HOLD wakes it", bool(d.wait("EVT mode=awake", m, 5)))
time.sleep(1.5)
check("and the touch that woke it did not open the menu", d.status().get("mode") != "menu")

# ---- a command wakes it and still runs ----
time.sleep(8)
check("asleep again", d.status().get("mode") == "sleep")
m = d.mark(); d.send("SHOW clock")
check("a real command wakes it", bool(d.wait("EVT mode=awake", m, 5)))
time.sleep(2)
st = d.status()
check("and the command was carried out (clock showing)", st.get("mode") == "widget:clock", st.get("mode"))

# ---- clock/weather never go to sleep ----
time.sleep(10)
check("the clock stays on screen (no sleeping in widgets)", d.status().get("mode") == "widget:clock")
d.cmd("EYES")

# ---- games never go to sleep ----
check("start a game", bool(d.cmd("GAME dino", "OK game dino")))
time.sleep(10)
st = d.status()
check("a game is not interrupted by the sleep timer", st.get("mode") == "game:dino", st.get("mode"))
d.send("EXIT"); time.sleep(2)

# ---- cycle mode: sleeps, wakes back into the cycle ----
d.cmd("AUTO"); time.sleep(8)
check("sleeps while cycling animations", d.status().get("mode") == "sleep")
d.send("TAP"); time.sleep(2.5)
st = d.status()
check("wakes back into cycling animations", st.get("mode", "").startswith("anim:"), st.get("mode"))
d.cmd("EYES")

# ---- never ----
check("SET sleep 0 (never)", bool(d.cmd("SET sleep 0", "OK sleep 0")))
time.sleep(10)
check("with 'never' it stays awake", d.status().get("mode", "").startswith("anim"))

# ---- setting persists across a restart? (status shows it) and restore the default ----
check("restore the 30 s default", bool(d.cmd("SET sleep 30", "OK sleep 30")))
check("stored value reads back", d.status().get("sleep") == "30")
d.stop = True
print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
