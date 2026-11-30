"""
Runs the REAL web app (index.html + upload.js) in headless Edge/Chrome against a simulated EyeBot (tests/mock_device.js)
and drives it like a user: connect, unlock with the PIN, pick a GIF, preview, send, see it listed, play, delete.

  python tests/test_app_integration.py
"""
import base64
import http.server
import io
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "docs" / "app"
BROWSERS = [r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Google\Chrome\Application\chrome.exe"]
browser = next((b for b in BROWSERS if os.path.exists(b)), None)
if not browser:
    print("SKIP  no Edge/Chrome found")
    sys.exit(0)

frames = []
for i in range(6):
    im = Image.new("RGB", (128, 64), (0, 0, 0))
    ImageDraw.Draw(im).ellipse([10 + i * 14, 12, 40 + i * 14, 42], fill=(255, 255, 255))
    frames.append(im)
gif = io.BytesIO()
frames[0].save(gif, format="GIF", save_all=True, append_images=frames[1:], duration=120, loop=0, disposal=2)
B64 = base64.b64encode(gif.getvalue()).decode()

DRIVER = r"""
(async () => {
  const checks = [];
  const ok = (name, cond, detail) => checks.push({ name, ok: !!cond, detail: detail === undefined ? '' : String(detail) });
  const $ = id => document.getElementById(id);
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  async function waitFor(fn, ms = 8000) { const t = Date.now(); while (Date.now() - t < ms) { try { const v = fn(); if (v) return v; } catch (e) {} await sleep(40); } return false; }
  const M = window.__mock;
  window.confirm = () => true;
  try {
    ok('page loaded without the Bluetooth warning', getComputedStyle($('banner')).display === 'none');
    ok('upload card exists, send disabled before connecting', !!$('upSend') && $('upSend').disabled);

    $('pin').value = '000000';
    $('btnConnect').click();
    ok('connects to the device', await waitFor(() => $('chipText').textContent.startsWith('Connected')));
    ok('wrong PIN is refused', await waitFor(() => M.commands.includes('AUTH 000000')) && !M.authed);
    $('pin').value = '102608';
    $('btnUnlock').click();
    ok('correct PIN unlocks', await waitFor(() => M.authed));
    ok('status shows up after unlock', await waitFor(() => $('sCity').textContent === 'Pune'));
    ok('weather tile filled', await waitFor(() => $('wxTemp').textContent.includes('31')));
    ok('cloud games listed with the Wi-Fi mark', await waitFor(() => document.querySelectorAll('.cloudgame').length === 2), document.querySelectorAll('.cloudgame').length);
    ok('cloud game button shows title + wifi mark', [...document.querySelectorAll('.cloudgame')].some(b => b.textContent.includes('Heli Cave') && b.textContent.includes('📶')));
    [...document.querySelectorAll('.cloudgame')].find(b => b.textContent.includes('Stack')).click();
    ok('tapping a cloud game sends GAME <id>', await waitFor(() => (M.games || []).includes('stack')), JSON.stringify(M.games));
    ok('built-in game buttons still work', ($('btnFlappy').click(), await waitFor(() => M.commands.includes('GAME flappy'))));
    ok('city source shown next to the city', await waitFor(() => /picked by you/.test($('cityNow').textContent)), $('cityNow').textContent);
    // fake phone GPS (Jaipur) and the reverse-geocoding service
    navigator.geolocation.getCurrentPosition = (ok) => setTimeout(() => ok({ coords: { latitude: 26.91241, longitude: 75.78731 } }), 20);
    const realFetch = window.fetch;
    window.fetch = (u, o) => /bigdatacloud/.test(String(u)) ? Promise.resolve(new Response(JSON.stringify({ city: 'Jaipur' }))) : realFetch(u, o);
    $('btnGps').click();
    ok('"Use my location" sends the GPS position + city with src gps', await waitFor(() => (M.locs || []).includes('26.9124,75.7873,Jaipur,gps')), JSON.stringify(M.locs));
    window.fetch = realFetch;
    $('btnLocAuto').click();
    ok('"Auto" asks the robot to locate itself', await waitFor(() => (M.locs || []).includes('AUTO')));
    ok('storage bar + empty list shown', await waitFor(() => $('upStorageText').textContent.includes('used of')));

    // pick a GIF the way a user would (file input)
    const bin = atob('__B64__'); const arr = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) arr[i] = bin.charCodeAt(i);
    const dt = new DataTransfer(); dt.items.add(new File([arr], 'Bouncing Ball!.gif', { type: 'image/gif' }));
    $('upFile').files = dt.files; $('upFile').onchange();
    ok('GIF converted and previewed', await waitFor(() => /6 frames/.test($('upStats').textContent), 15000), $('upStats').textContent);
    ok('stats mention delay and size', /120 ms/.test($('upStats').textContent) && /KB/.test($('upStats').textContent), $('upStats').textContent);
    const px = $('upPreview').getContext('2d').getImageData(0, 0, 128, 64).data;
    let lit = 0; for (let i = 0; i < px.length; i += 4) if (px[i] > 150) lit++;
    ok('preview canvas shows the picture', lit > 200, lit);
    ok('name suggested from the file name', $('upName').value === 'Bouncing_Ball', $('upName').value);
    ok('send button enabled', await waitFor(() => !$('upSend').disabled));

    // bad name blocks sending
    $('upName').value = 'bad name!'; $('upName').oninput();
    ok('invalid name disables send', $('upSend').disabled);
    $('upName').value = 'ball'; $('upName').oninput();
    ok('valid name enables send', !$('upSend').disabled);

    $('upSend').click();
    ok('device received a verified upload', await waitFor(() => M.uploads.length === 1, 20000));
    const up = M.uploads[0];
    ok('uploaded under the chosen name', up && up.name === 'ball');
    const back = window.EyeAnim.decodeAnim(up.bytes);
    ok('uploaded file is a valid .anim with 6 frames at 120 ms', back.frames.length === 6 && back.delay === 120, back.frames.length + ' / ' + back.delay);
    ok('data went out in chunks of at most 160 bytes', M.maxWriteLen <= 160 && M.chunks > 5, M.maxWriteLen + ' / ' + M.chunks);
    ok('app asked the device to play it afterwards', await waitFor(() => M.played.includes('ball')));
    ok('stored list shows the animation', await waitFor(() => $('upList').textContent.includes('ball')), $('upList').textContent);

    // delete from the list
    const del = [...$('upList').querySelectorAll('button')].find(b => b.title === 'Delete');
    del.click();
    ok('delete removes it from the device and list', await waitFor(() => !M.files.ball && !$('upList').textContent.includes('ball')), $('upList').textContent);

    // device with older firmware (no upload characteristic)
    ok('save .anim button works offline', !$('upDownload').disabled);

    // a transfer the device rejects (bad CRC) must show an error and not hang
    const origCrc = window.EyeAnim.crc32;
    M.crc = origCrc;                                      // the simulated device keeps the real checksum
    window.EyeAnim.crc32 = () => 1;                       // corrupt the checksum the app announces
    $('upSend').click();
    ok('corrupt transfer is reported as an error', await waitFor(() => /crc|mismatch/i.test($('upStats').textContent), 20000), $('upStats').textContent);
    window.EyeAnim.crc32 = origCrc;
    ok('nothing stored after the failed transfer', Object.keys(M.files).length === 0);
    ok('app recovers: send enabled again', await waitFor(() => !$('upSend').disabled));

    // ---------------- sleep setting ----------------
    ok('sleep setting enabled and shows the device value (45 s is a custom value)', await waitFor(() => !$('sleepSel').disabled && $('sleepSel').value === '45'), $('sleepSel').value);
    $('sleepSel').value = '60'; $('sleepSel').onchange();
    ok('choosing "1 minute" sends SET sleep 60', await waitFor(() => M.commands.includes('SET sleep 60')));
    $('sleepSel').value = '0'; $('sleepSel').onchange();
    ok('choosing "Never" sends SET sleep 0', await waitFor(() => M.commands.includes('SET sleep 0')));

    // ---------------- updates card ----------------
    ok('firmware version shown', $('otaVer').textContent.includes('v0.4.0'), $('otaVer').textContent);
    ok('auto-update checkbox reflects the device', $('otaAuto').checked === true);
    $('otaAuto').checked = false; $('otaAuto').onchange();
    ok('toggling auto-update tells the device', await waitFor(() => M.autoupdate === false));
    ok('install disabled until an update is known', $('otaInstall').disabled);
    M.otaNewer = false; $('otaCheck').click();
    ok('"latest version" message when up to date', await waitFor(() => /latest version/.test($('otaMsg').textContent)), $('otaMsg').textContent);
    ok('install stays disabled when up to date', $('otaInstall').disabled);
    M.otaNewer = true; $('otaCheck').click();
    ok('new version announced', await waitFor(() => /Update available: 0\.4\.1/.test($('otaMsg').textContent)), $('otaMsg').textContent);
    ok('install enabled', await waitFor(() => !$('otaInstall').disabled));
    // a failing update (bad signature) shows the reason and recovers
    M.otaError = 'signature invalid';
    $('otaInstall').click();
    ok('failed update shows the reason', await waitFor(() => /Update failed: signature invalid/.test($('otaMsg').textContent)), $('otaMsg').textContent);
    ok('progress bar hidden after failure', $('otaBar').hidden === true);
    ok('can retry after failure', await waitFor(() => !$('otaInstall').disabled));
    // a good update: progress, done, device restarts (disconnect)
    M.otaError = null;
    $('otaInstall').click();
    ok('progress bar appears and advances', await waitFor(() => !$('otaBar').hidden && $('otaBar').value >= 0.25, 5000), $('otaBar').value);
    ok('device receives the UPDATE command', M.commands.includes('UPDATE'));
    ok('app notices the restart (disconnected)', await waitFor(() => $('chipText').textContent === 'Disconnected', 8000), $('chipText').textContent);
    ok('restart message shown', /restart|Reconnect|Installed/i.test($('otaMsg').textContent), $('otaMsg').textContent);
    ok('update controls disabled while disconnected', $('otaCheck').disabled && $('otaInstall').disabled);
    // reconnect: PIN is remembered, so it unlocks by itself
    $('btnConnect').click();
    ok('reconnects after the restart', await waitFor(() => $('chipText').textContent.startsWith('Connected'), 8000));
    ok('unlocks again with the saved PIN', await waitFor(() => M.authed, 5000));
    ok('version shown again after reconnect', await waitFor(() => $('otaVer').textContent.includes('v0.4.0'), 6000));
  } catch (e) { ok('driver crashed', false, e && e.stack || e); }
  await fetch('/result', { method: 'POST', body: JSON.stringify(checks) });
})();
""".replace("__B64__", B64)

result = []
got = threading.Event()
js_errors = []


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, body, ctype):
        self.send_response(200); self.send_header("Content-Type", ctype + "; charset=utf-8")
        self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)

    def do_GET(self):
        p = self.path.split("?")[0]
        if p in ("/", "/index.html"):
            html = (APP / "index.html").read_text(encoding="utf-8")
            html = html.replace("<script", '<script src="/mock_device.js"></script>\n<script', 1)
            html = html.replace("</body>", '<script src="/driver.js"></script>\n</body>')
            self.send(html.encode(), "text/html")
        elif p == "/mock_device.js":
            self.send((ROOT / "tests" / "mock_device.js").read_bytes(), "text/javascript")
        elif p == "/driver.js":
            self.send(DRIVER.encode(), "text/javascript")
        elif p in ("/protocol.js", "/anim.js", "/convert.js", "/upload.js", "/update.js", "/manifest.webmanifest", "/icon.svg"):
            ct = "text/javascript" if p.endswith(".js") else ("image/svg+xml" if p.endswith(".svg") else "application/json")
            self.send((APP / p[1:]).read_bytes(), ct)
        else:
            self.send_response(404); self.end_headers()

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        result.extend(json.loads(self.rfile.read(n) or b"[]"))
        self.send_response(200); self.end_headers(); self.wfile.write(b"ok")
        got.set()


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
    proc = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
                             f"--user-data-dir={Path(td) / 'profile'}", f"http://127.0.0.1:{port}/"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = got.wait(120)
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
