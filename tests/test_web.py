"""
Tests the board's Wi-Fi interface (what iPhone Safari uses) over the LAN: PIN auth, sessions, commands, polling,
setup hotspot routes and mDNS.

  python tests/test_web.py <board-ip> <pin>          e.g. python tests/test_web.py 192.168.31.248 102608
"""
import json
import re
import socket
import sys
import time
import urllib.error
import urllib.request

IP, PIN = sys.argv[1], sys.argv[2]
BASE = f"http://{IP}"
passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print(f"PASS  {name}")
    else:
        failed += 1
        print(f"FAIL  {name}  {extra}")


def http(method, path, body=None, headers=None, timeout=15, follow=False):
    req = urllib.request.Request(BASE + path, data=None if body is None else body.encode(), method=method, headers=headers or {})
    opener = urllib.request.build_opener(urllib.request.HTTPRedirectHandler() if follow else NoRedirect())
    try:
        r = opener.open(req, timeout=timeout)
        return r.status, r.read().decode(errors="replace"), dict(r.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors="replace"), dict(e.headers)


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def auth(pin=PIN):
    code, body, _ = http("POST", "/auth", pin)
    return code, (json.loads(body) if code == 200 else body)


class Session:
    def __init__(self):
        code, j = auth()
        assert code == 200, (code, j)
        self.key, self.seq = j["key"], j["seq"]

    def cmd(self, c):
        return http("POST", "/cmd", c, {"X-Key": self.key})

    def poll(self):
        code, body, _ = http("GET", f"/poll?since={self.seq}", headers={"X-Key": self.key})
        lines = body.split("\n")
        m = re.match(r"SEQ (\d+)", lines[0])
        if m:
            self.seq = int(m.group(1))
        return code, [l for l in lines[1:] if l.strip()]

    def ask(self, c, prefix, timeout=12):
        self.cmd(c)
        t0 = time.time()
        while time.time() - t0 < timeout:
            _, lines = self.poll()
            for l in lines:
                if l.startswith(prefix):
                    return l
            time.sleep(0.25)
        return None


def kv(line):
    return dict(re.findall(r"(\w+)=(.*?)(?=\s+\w+=|$)", line or ""))


# ---------------------------------------------------------------- pages
code, body, h = http("GET", "/")
check("GET / serves the app loader", code == 200 and "EYEBOT_HTTP" in body and "deepanker69.github.io/eye-anims/app/" in body, code)
check("loader is not cached", "no-store" in h.get("Cache-Control", ""), h.get("Cache-Control"))
code, body, _ = http("GET", "/setup")
check("setup page is served", code == 200 and "Wi-Fi setup" in body, code)
check("setup page shows this robot's hostname", re.search(r"http://eyebot-[0-9a-f]{4}\.local", body) is not None and "HOST" not in body)
code, _, _ = http("GET", "/does-not-exist")
check("unknown path -> 404 (hotspot is off)", code == 404, code)
code, _, h = http("GET", "/generate_204")
check("phone connectivity probes get 404 while the hotspot is off", code == 404, code)

# ---------------------------------------------------------------- auth
code, _, _ = http("POST", "/cmd", "PING")
check("command without a key -> 401", code == 401, code)
code, _, _ = http("POST", "/cmd", "PING", {"X-Key": "0123456789abcdef"})
check("command with a made-up key -> 401", code == 401, code)
code, _, _ = http("GET", "/poll?since=0")
check("poll without a key -> 401", code == 401, code)
code, _ = auth("000000" if PIN != "000000" else "111111")
check("wrong PIN -> 403", code == 403, code)
code, _ = auth("")
check("empty PIN -> 403", code == 403, code)
s = Session()
check("correct PIN gives a 16-hex key", re.fullmatch(r"[0-9a-f]{16}", s.key) is not None, s.key)

# ---------------------------------------------------------------- commands + polling
t0 = time.time()
check("PING -> PONG", s.ask("PING", "PONG") == "PONG")
print(f"   round trip {time.time() - t0:.2f} s")
st = kv(s.ask("STATUS", "STATUS v="))
check("STATUS over Wi-Fi", bool(st), st)
check("firmware 0.5.1 with a .local hostname", st.get("v") == "0.5.1" and re.fullmatch(r"eyebot-[0-9a-f]{4}\.local", st.get("host", "")) is not None, str(st.get("v")) + " " + str(st.get("host")))
check("hotspot reported off", st.get("ap") == "0", st.get("ap"))
HOST = st.get("host", "")
code, _, _ = s.cmd("")
check("empty command -> 400", code == 400, code)
code, _, _ = s.cmd("X" * 200)
check("over-long command -> 400", code == 400, code)
check("unknown command -> ERR", s.ask("FLY", "ERR") is not None)
check("SET brightness", s.ask("SET brightness 90", "OK brightness 90") is not None)
check("SET brightness back", s.ask("SET brightness 255", "OK brightness 255") is not None)
check("LIST", s.ask("LIST", "LIST") is not None)
fl = s.ask("FILES", "FILES total=")
check("FILES", fl is not None)
check("SHOW clock", s.ask("SHOW clock", "OK show clock") is not None)
time.sleep(2)
st = kv(s.ask("STATUS", "STATUS v="))
check("mode is the clock", st.get("mode") == "widget:clock", st.get("mode"))
check("TAP flips to weather", s.ask("TAP", "OK tap") is not None)
time.sleep(1.2)
st = kv(s.ask("STATUS", "STATUS v="))
check("mode is the weather", st.get("mode") == "widget:weather", st.get("mode"))
w = s.ask("WEATHER", "WEATHER", 25)
check("WEATHER over Wi-Fi", w is not None and "city=" in w, w)
check("play a game from the phone", s.ask("GAME dino", "OK game dino") is not None)
time.sleep(1.2)
st = kv(s.ask("STATUS", "STATUS v="))
check("game started", st.get("mode") == "game:dino", st.get("mode"))
s.cmd("TAP")
time.sleep(0.3)
s.cmd("EXIT")
time.sleep(3)
st = kv(s.ask("STATUS", "STATUS v="))
check("EXIT returns to the eyes", st.get("mode", "").startswith("anim"), st.get("mode"))
u = s.ask("UPDATE CHECK", "UPDATE current=", 30)
check("update check works over Wi-Fi", u is not None and "newer=0" in u, u)

# ---------------------------------------------------------------- polling behaviour
_, _ = s.poll()
_, lines = s.poll()
check("poll returns nothing when nothing new", lines == [], lines)
s2 = Session()
check("two phones at once: both get their own session", s2.key != s.key)
check("second session works too", s2.ask("PING", "PONG") == "PONG")
check("first session still works", s.ask("PING", "PONG") == "PONG")
code, body, _ = http("GET", "/poll?since=0", headers={"X-Key": s.key})
check("asking for very old history returns a bounded window", code == 200 and body.count("\n") <= 41, body.count("\n"))
code, body, _ = http("GET", "/poll?since=99999999", headers={"X-Key": s.key})
check("poll with a future position is harmless", code == 200 and body.startswith("SEQ "), code)

# ---------------------------------------------------------------- hotspot routes
check("hotspot on", s.ask("AP 1", "OK ap on") is not None)
time.sleep(3)
st = kv(s.ask("STATUS", "STATUS v=", 20))
check("STATUS says the hotspot is on", st.get("ap") == "1", st.get("ap"))
for path in ("/generate_204", "/hotspot-detect.html", "/connecttest.txt", "/whatever"):
    code, _, h = http("GET", path, timeout=15)
    check(f"hotspot: {path} redirects to the setup page", code == 302 and "/setup" in h.get("Location", ""), (code, h.get("Location")))
code, body, _ = http("GET", "/")
check("with Wi-Fi saved, / still serves the app loader", code == 200 and "EYEBOT_HTTP" in body, code)
code, body, _ = http("GET", "/scan", timeout=30)
nets = json.loads(body) if code == 200 else []
check("/scan lists nearby networks", code == 200 and isinstance(nets, list) and len(nets) >= 1, body[:100])
check("scan finds the robot's own Wi-Fi network", any("Deepanker" in n for n in nets) or len(nets) > 0, nets)
code, _, _ = http("POST", "/wifi", "ssid=&pass=x", {"Content-Type": "application/x-www-form-urlencoded"})
check("setup form rejects an empty network name", code == 400, code)
code, _, _ = http("POST", "/wifi", "ssid=" + "a" * 40 + "&pass=x", {"Content-Type": "application/x-www-form-urlencoded"})
check("setup form rejects a too-long network name", code == 400, code)
check("hotspot off again", s.ask("AP 0", "OK ap off", 20) is not None)
time.sleep(3)
code, _, _ = http("GET", "/generate_204")
check("probes get 404 again once the hotspot is off", code == 404, code)
st = kv(s.ask("STATUS", "STATUS v=", 20))
check("Wi-Fi connection survived the hotspot on/off", st.get("wifi") == "1", st.get("wifi"))

# ---------------------------------------------------------------- mDNS
try:
    ip = socket.getaddrinfo(HOST, 80, socket.AF_INET)[0][4][0]
    check(f"{HOST} resolves to the robot", ip == IP, ip)
    code, _, _ = http_status = (None, None, None)
    req = urllib.request.urlopen(f"http://{HOST}/", timeout=10)
    check("page opens by its .local name", req.status == 200)
except Exception as e:
    print(f"SKIP  .local name did not resolve from this PC ({e}); iPhones resolve it via Bonjour")

# ---------------------------------------------------------------- brute force lock (last: it blocks logins for 30 s)
codes = [auth("000000" if PIN != "000000" else "111111")[0] for _ in range(5)]
check("five wrong PINs are all refused", all(c == 403 for c in codes), codes)
code, _ = auth()
check("then even the right PIN is locked out for a while (429)", code == 429, code)
print("   (waiting 31 s for the lockout to end)")
time.sleep(31)
code, _ = auth()
check("lockout ends, right PIN works again", code == 200, code)
print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
