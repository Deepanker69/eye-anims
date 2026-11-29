"""
Runs the real web app in Wi-Fi (HTTP) mode in headless Edge/Chrome against the REAL board, through a small local proxy
(the app thinks it was opened from the robot, like on an iPhone). Drives it like a user.

  python tests/test_app_http_ui.py <board-ip> <pin>
"""
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

IP, PIN = sys.argv[1], sys.argv[2]
ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "docs" / "app"
BROWSERS = [r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Google\Chrome\Application\chrome.exe"]
browser = next((b for b in BROWSERS if os.path.exists(b)), None)
if not browser:
    print("SKIP  no Edge/Chrome found")
    sys.exit(0)

DRIVER = r"""
(async () => {
  const checks = [];
  const ok = (name, cond, detail) => checks.push({ name, ok: !!cond, detail: detail === undefined ? '' : String(detail) });
  const $ = id => document.getElementById(id);
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  async function waitFor(fn, ms = 10000) { const t = Date.now(); while (Date.now() - t < ms) { try { const v = fn(); if (v) return v; } catch (e) {} await sleep(50); } return false; }
  const cmds = async () => (await (await fetch('/__cmds')).json());
  window.confirm = () => true;
  try {
    ok('no Bluetooth warning in Wi-Fi mode', getComputedStyle($('banner')).display === 'none');
    ok('connect button is enabled and says Connect', !$('btnConnect').disabled && /Connect/.test($('btnConnect').textContent), $('btnConnect').textContent);
    ok('app knows it is in Wi-Fi mode', window.EyeBridge && window.EyeBridge.http === true);

    $('pin').value = '000000';
    $('btnConnect').click();
    ok('wrong PIN is refused with a message', await waitFor(() => /Wrong PIN/.test($('toast').textContent), 8000), $('toast').textContent);
    ok('still disconnected after a wrong PIN', $('chipText').textContent === 'Disconnected', $('chipText').textContent);

    $('pin').value = '__PIN__';
    $('btnConnect').click();
    ok('right PIN connects', await waitFor(() => $('chipText').textContent.startsWith('Connected'), 10000), $('chipText').textContent);
    ok('status panel fills in', await waitFor(() => $('sCity').textContent !== '-' && $('sIp').textContent !== '-', 10000), $('sIp').textContent);
    ok('Wi-Fi shows connected', $('sWifi').textContent === 'Connected', $('sWifi').textContent);
    ok('firmware version shown', await waitFor(() => /v0\.5\.1/.test($('otaVer').textContent), 8000), $('otaVer').textContent);
    ok('animation list loaded', await waitFor(() => document.querySelectorAll('#anims button').length >= 1, 8000));
    ok('weather tile filled automatically', await waitFor(() => /°C/.test($('wxTemp').textContent), 25000), $('wxTemp').textContent);

    // settings through the UI
    const br = $('bright'); br.value = 120; br.dispatchEvent(new Event('input')); br.dispatchEvent(new Event('change'));
    ok('brightness slider sends SET', await waitFor(async () => (await cmds()).some(c => c === 'SET brightness 120'), 6000));
    br.value = 255; br.dispatchEvent(new Event('input')); br.dispatchEvent(new Event('change'));
    ok('brightness restored', await waitFor(async () => (await cmds()).filter(c => c === 'SET brightness 255').length >= 1, 6000));

    // games from the phone
    $('btnFlappy').click();
    ok('Flappy starts on the robot', await waitFor(() => /game/.test($('sMode').textContent) && /flappy/.test($('sMode').textContent), 10000), $('sMode').textContent);
    $('pad').dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, cancelable: true }));
    ok('TAP pad sends TAP', await waitFor(async () => (await cmds()).includes('TAP'), 5000));
    $('btnExit').click();
    ok('Exit leaves the game', await waitFor(() => !/game/.test($('sMode').textContent), 10000), $('sMode').textContent);

    // clock + eyes
    $('btnClock').click();
    ok('clock shows on the robot', await waitFor(() => /widget/.test($('sMode').textContent) && /clock/.test($('sMode').textContent), 10000), $('sMode').textContent);
    $('btnEyes').click();
    ok('back to the eyes', await waitFor(() => /anim/.test($('sMode').textContent), 10000), $('sMode').textContent);

    // cards that depend on the transport
    ok('upload explains it needs Bluetooth here', /Bluetooth/.test($('upStats').textContent), $('upStats').textContent);
    ok('upload send stays disabled over Wi-Fi', $('upSend').disabled);
    $('otaCheck').click();
    ok('update check works over Wi-Fi', await waitFor(() => /latest version/.test($('otaMsg').textContent), 25000), $('otaMsg').textContent);

    // command box
    $('raw').value = 'PING'; $('btnRaw').click();
    ok('raw command box works', await waitFor(() => /PONG/.test($('log').textContent), 6000));

    // disconnect / reconnect
    $('btnDisconnect').click();
    ok('disconnect works', await waitFor(() => $('chipText').textContent === 'Disconnected', 4000));
    ok('controls disabled again', $('btnFlappy').disabled && $('pad').disabled);
    $('btnConnect').click();
    ok('reconnects', await waitFor(() => $('chipText').textContent.startsWith('Connected'), 10000));
    ok('and shows status again', await waitFor(() => $('sCity').textContent !== '-', 10000));
  } catch (e) { ok('driver crashed', false, e && e.stack || e); }
  await fetch('/result', { method: 'POST', body: JSON.stringify(checks) });
})();
""".replace("__PIN__", PIN)

result = []
cmds_seen = []
got = threading.Event()


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, body, ctype, code=200):
        self.send_response(code); self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)

    def proxy(self, method):
        n = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(n) if n else None
        if self.path.startswith("/cmd") and body:
            cmds_seen.append(body.decode(errors="replace"))
        req = urllib.request.Request(f"http://{IP}{self.path}", data=body, method=method,
                                     headers={k: v for k, v in self.headers.items() if k.lower() == "x-key"})
        try:
            r = urllib.request.urlopen(req, timeout=40)
            self.send(r.read(), r.headers.get("Content-Type", "text/plain"), r.status)
        except urllib.error.HTTPError as e:
            self.send(e.read(), e.headers.get("Content-Type", "text/plain"), e.code)
        except Exception as e:
            self.send(str(e).encode(), "text/plain", 502)

    def do_GET(self):
        p = self.path.split("?")[0]
        if p in ("/", "/index.html"):
            html = (APP / "index.html").read_text(encoding="utf-8")
            html = html.replace("<script", "<script>window.EYEBOT_HTTP=true;</script>\n<script", 1)
            html = html.replace("</body>", '<script src="/driver.js"></script>\n</body>')
            self.send(html.encode(), "text/html; charset=utf-8")
        elif p == "/driver.js":
            self.send(DRIVER.encode(), "text/javascript; charset=utf-8")
        elif p == "/__cmds":
            self.send(json.dumps(cmds_seen).encode(), "application/json")
        elif p == "/poll":
            self.proxy("GET")
        elif p in ("/protocol.js", "/anim.js", "/convert.js", "/upload.js", "/update.js", "/manifest.webmanifest", "/icon.svg"):
            ct = "text/javascript" if p.endswith(".js") else ("image/svg+xml" if p.endswith(".svg") else "application/json")
            self.send((APP / p[1:]).read_bytes(), ct + "; charset=utf-8")
        else:
            self.send(b"nf", "text/plain", 404)

    def do_POST(self):
        if self.path == "/result":
            n = int(self.headers.get("Content-Length", 0))
            result.extend(json.loads(self.rfile.read(n) or b"[]"))
            self.send(b"ok", "text/plain")
            got.set()
        else:
            self.proxy("POST")


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
    proc = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
                             f"--user-data-dir={Path(td) / 'profile'}", f"http://127.0.0.1:{port}/"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = got.wait(240)
    subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
    time.sleep(1.5)
srv.shutdown()
if not ok:
    print("FAIL  the page never reported results")
    sys.exit(1)
failed = 0
for c in result:
    print(("PASS  " if c["ok"] else "FAIL  ") + c["name"] + ("" if c["ok"] or not c["detail"] else "   -> " + c["detail"][:200]))
    failed += 0 if c["ok"] else 1
print(f"\n{len(result) - failed} passed, {failed} failed")
sys.exit(1 if failed else 0)
