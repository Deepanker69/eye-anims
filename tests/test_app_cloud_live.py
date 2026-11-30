"""
The REAL web app in headless Edge/Chrome, connected to the REAL robot over the internet only (public broker, no
Bluetooth, no mock): the way an iPhone in Safari uses it. The link code is read from the robot over USB.

  python tests/test_app_cloud_live.py COM9
"""
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev  # noqa: E402
APP = Path(__file__).resolve().parent.parent / "docs" / "app"
BROWSERS = [r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Google\Chrome\Application\chrome.exe", "/usr/bin/google-chrome", "/usr/bin/chromium"]
browser = next((b for b in BROWSERS if os.path.exists(b)), None)
if not browser:
    print("SKIP  no Edge/Chrome found")
    sys.exit(0)

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
d = Dev(PORT)
d.cmd("PING", "PONG", 3)
r = d.cmd("CLOUD", "CLOUD")
code = r.split("code=", 1)[1].strip() if r and "code=" in r else ""
city = d.status().get("city", "")
d.s.close()

DRIVER = r"""
(async () => {
  const checks = [];
  const ok = (name, cond, detail) => checks.push({ name, ok: !!cond, detail: detail === undefined ? '' : String(detail) });
  const $ = id => document.getElementById(id);
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  async function waitFor(fn, ms = 15000) { const t = Date.now(); while (Date.now() - t < ms) { try { const v = fn(); if (v) return v; } catch (e) {} await sleep(100); } return false; }
  try {
    Object.defineProperty(navigator, 'bluetooth', { value: undefined, configurable: true });   // like iPhone Safari
    localStorage.setItem('eyebotLink', '__CODE__');
    $('btnCloud').hidden = false;
    const t0 = Date.now();
    $('btnCloud').click();
    ok('connected over the internet', await waitFor(() => /^Connected.*internet/.test($('chipText').textContent)), $('chipText').textContent);
    ok('the real robot answers (city from its STATUS)', await waitFor(() => $('sCity').textContent === '__CITY__'), $('sCity').textContent);
    ok('firmware version shown', /0\.1[1-9]/.test($('fwline').textContent), $('fwline').textContent);
    checks.push({ name: 'time to first status: ' + (Date.now() - t0) + ' ms', ok: true, detail: '' });
    ok('animation list arrives', await waitFor(() => document.querySelectorAll('#anims button').length >= 20), document.querySelectorAll('#anims button').length);
    ok('weather arrives', await waitFor(() => /°C/.test($('wxTemp').textContent), 25000), $('wxTemp').textContent);
    $('btnEyes').click();
    await sleep(1500);
    ok('still connected after a command', /^Connected/.test($('chipText').textContent));
    $('btnDisconnect').click();
  } catch (e) { ok('driver crashed', false, e && e.stack || e); }
  await fetch('/result', { method: 'POST', body: JSON.stringify(checks) });
})();
""".replace("__CODE__", code).replace("__CITY__", city)

result, got = [], threading.Event()


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, body, ctype):
        self.send_response(200); self.send_header("Content-Type", ctype + "; charset=utf-8")
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)

    def do_GET(self):
        p = self.path.split("?")[0]
        if p in ("/", "/index.html"):
            html = (APP / "index.html").read_text(encoding="utf-8").replace("</body>", '<script src="/driver.js"></script>\n</body>')
            self.send(html.encode(), "text/html")
        elif p == "/driver.js":
            self.send(DRIVER.encode(), "text/javascript")
        elif (APP / p[1:]).is_file():
            self.send((APP / p[1:]).read_bytes(), "text/javascript" if p.endswith(".js") else "application/octet-stream")
        else:
            self.send_response(404); self.end_headers()

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        result.extend(json.loads(self.rfile.read(n) or b"[]")); self.send_response(200); self.end_headers(); got.set()


if not code.startswith("EB1."):
    print("FAIL  no link code from the robot", r)
    sys.exit(1)
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
    extra = ["--no-sandbox"] if os.name != "nt" else []
    proc = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--no-first-run", *extra, f"--user-data-dir={Path(td) / 'p'}",
                             f"http://127.0.0.1:{srv.server_address[1]}/"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = got.wait(120)
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
    else:
        proc.kill()
    time.sleep(1.5)
srv.shutdown()
if not ok:
    print("FAIL  the page never reported results"); sys.exit(1)
failed = sum(0 if c["ok"] else 1 for c in result)
for c in result:
    print(("PASS  " if c["ok"] else "FAIL  ") + c["name"] + ("" if c["ok"] or not c["detail"] else "   -> " + c["detail"][:200]))
print(f"\n{len(result) - failed} passed, {failed} failed")
sys.exit(1 if failed else 0)
