"""
Runs the REAL web app (index.html + update.js) in headless Edge/Chrome against a simulated EyeBot (tests/mock_device.js)
and drives it like a user: connect, allow the phone with a touch on the robot, animations, games, location, night mode,
developer mode, sleep setting, updates, reconnect (no touch needed the second time) and a refused pairing.

  python tests/test_app_integration.py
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

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "docs" / "app"
BROWSERS = [r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Google\Chrome\Application\chrome.exe",
            "/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser"]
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
  async function waitFor(fn, ms = 8000) { const t = Date.now(); while (Date.now() - t < ms) { try { const v = fn(); if (v) return v; } catch (e) {} await sleep(40); } return false; }
  const M = window.__mock;
  window.confirm = () => true;
  try {
    ok('page loaded without the Bluetooth warning', getComputedStyle($('banner')).display === 'none');
    ok('no PIN box any more', !$('pin') && !$('btnUnlock'));
    ok('removed features are gone (uploads, cycle, default, loops)', !$('upSend') && !$('btnAuto') && !$('btnNext') && !$('btnDefault') && !$('loops'));
    ok('developer log hidden by default', $('devCard').hidden === true);

    // opened from the robot's QR code (?qr): a big welcome "Connect" button
    ok('QR link shows the welcome card', getComputedStyle($('welcome')).display === 'block');
    ok('encrypted badge hidden before connecting', !$('lockChip').classList.contains('on'));
    // first connection: the robot asks for a touch, the "finger" taps, the phone is allowed
    $('btnWelcome').click();
    ok('connects to the device', await waitFor(() => $('chipText').textContent.startsWith('Connected')));
    ok('welcome card goes away once connected', getComputedStyle($('welcome')).display === 'none');
    ok('app introduces itself with HELLO <token>', await waitFor(() => M.commands.some(c => /^HELLO [0-9a-f]{32}$/.test(c))), M.commands.join('|'));
    ok('"touch the robot" shown while it waits', await waitFor(() => $('pairBox').style.display === 'block'));
    ok('allowed after the touch', await waitFor(() => M.authed));
    ok('pairing hint hidden again', await waitFor(() => $('pairBox').style.display === 'none'));
    const token = localStorage.getItem('eyebotToken');
    ok('token kept in the browser', /^[0-9a-f]{32}$/.test(token || ''), token);
    ok('status shows up', await waitFor(() => $('sCity').textContent === 'Pune'));
    ok('over Bluetooth the app also saves the internet link code', await waitFor(() => localStorage.getItem('eyebotLink') === M.linkCode), localStorage.getItem('eyebotLink'));
    ok('"Connect over internet" button appears', await waitFor(() => !$('btnCloud').hidden));
    ok('Claude Code card: commands ready, hidden by default', await waitFor(() => !$('ccCmds').hidden && /hidden/.test($('ccWin').textContent)), $('ccWin').textContent);
    $('ccShow').click();
    const cw = $('ccWin').textContent, cn = $('ccNix').textContent;
    ok('Windows command: download, SHA-256 check, install with the link code', cw.includes('/claude/eyebot.js') && /Get-FileHash .* -ne '[0-9a-f]{64}'/.test(cw) && cw.includes('install ' + M.linkCode), cw);
    ok('Mac/Linux command: download, SHA-256 check, install with the link code', cn.includes('curl -fsSL') && /echo "[0-9a-f]{64}  /.test(cn) && cn.includes('install ' + M.linkCode), cn);
    $('ccShow').click();
    ok('hidden again', /hidden/.test($('ccWin').textContent));
    ok('paired phones shown', await waitFor(() => $('sPhones').textContent === '1'), $('sPhones').textContent);
    ok('Claude usage shown', await waitFor(() => $('sClaude').textContent === 'session 42% · week 13%'), $('sClaude').textContent);
    ok('battery: not connected', $('sBat').textContent === 'not connected', $('sBat').textContent);
    $('batteryOn').checked = true; $('batteryOn').onchange();
    ok('battery switch sends SET battery 1 and the level shows', await waitFor(() => M.commands.includes('SET battery 1') && $('sBat').textContent === '76%'), $('sBat').textContent);
    ok('notifications switch reflects the robot', $('notifyOn').checked === true);
    $('notifyAll').checked = true; $('notifyAll').onchange();
    ok('"every app" sends SET notifyall 1', await waitFor(() => M.commands.includes('SET notifyall 1')));
    ok('power card: Balanced selected, estimate shown', await waitFor(() => document.querySelector('#powModes button[data-m="1"]').classList.contains('primary') && /hours on a 480 mAh/.test($('powEst').textContent)), $('powEst').textContent);
    document.querySelector('#powModes button[data-m="2"]').click();
    ok('Saver button sends SET pmode 2 and becomes selected', await waitFor(() => M.commands.includes('SET pmode 2') && document.querySelector('#powModes button[data-m="2"]').classList.contains('primary')));
    const est = parseFloat($('powEst').textContent.replace('≈ ', ''));
    ok('Saver estimate is longer than Full would be', est > 5, $('powEst').textContent);   // Full ~ 3.3 h on 480 mAh
    window.confirm = () => false;
    $('wifiOn').checked = false; $('wifiOn').onchange();
    ok('switching Wi-Fi off asks first (cancel keeps it on)', $('wifiOn').checked === true && !M.commands.includes('SET wifi 0'));
    window.confirm = () => true;
    $('wifiOn').checked = false; $('wifiOn').onchange();
    ok('confirmed: SET wifi 0 sent', await waitFor(() => M.commands.includes('SET wifi 0')));
    $('wifiOn').checked = true; $('wifiOn').onchange();
    ok('saved networks listed, the connected one marked', await waitFor(() => /Mock Net\s+· connected/.test($('netList').textContent)), $('netList').textContent);
    $('ssid').value = 'Phone Hotspot'; $('pass').value = 'secret123'; $('btnWifi').click();
    ok('adding a hotspot keeps the home network (2 saved, newest first)', await waitFor(() => $('netList').querySelectorAll('.frow').length === 2 && /^📶 Phone Hotspot/.test($('netList').textContent)), $('netList').textContent);
    [...$('netList').querySelectorAll('button')].find(b => b.title === 'Forget Phone Hotspot').click();
    ok('forget one network sends FORGET <name>', await waitFor(() => M.commands.includes('FORGET Phone Hotspot') && $('netList').querySelectorAll('.frow').length === 1));
    ok('weather tile filled', await waitFor(() => $('wxTemp').textContent.includes('31')));
    ok('animations listed', await waitFor(() => document.querySelectorAll('#anims button').length === 3));
    [...document.querySelectorAll('#anims button')].find(b => b.dataset.name === 'happy').click();
    ok('tapping an animation sends PLAY', await waitFor(() => M.played.includes('happy')));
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

    // ---------------- night mode ----------------
    ok('night mode reflects the robot (on, 11 pm - 7 am)', await waitFor(() => $('night').checked && $('nightFrom').value === '23' && $('nightTo').value === '7'),
       $('night').checked + ' ' + $('nightFrom').value + ' ' + $('nightTo').value);
    ok('hours shown as am/pm', $('nightFrom').selectedOptions[0].textContent === '11 pm', $('nightFrom').selectedOptions[0].textContent);
    $('nightFrom').value = '22'; $('nightFrom').onchange();
    ok('changing "From" sends SET nightfrom 22', await waitFor(() => M.commands.includes('SET nightfrom 22')));
    $('night').checked = false; $('night').onchange();
    ok('switching it off sends SET night 0', await waitFor(() => M.commands.includes('SET night 0')));
    ok('"off" shown', await waitFor(() => /off/.test($('nightNow').textContent)), $('nightNow').textContent);

    // ---------------- developer mode ----------------
    for (let i = 0; i < 5; i++) document.querySelector('header .eyes').dispatchEvent(new MouseEvent('click'));
    ok('5 taps on the logo show the developer log', $('devCard').hidden === false);
    $('raw').value = 'PING'; $('btnRaw').click();
    ok('raw command box works', await waitFor(() => $('log').textContent.includes('PONG')));
    for (let i = 0; i < 5; i++) document.querySelector('header .eyes').dispatchEvent(new MouseEvent('click'));
    ok('5 more taps hide it again', $('devCard').hidden === true);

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

    // reconnect: the robot knows this phone, so no touch is needed
    const prompts = M.pairPrompts;
    $('btnConnect').click();
    ok('reconnects after the restart', await waitFor(() => $('chipText').textContent.startsWith('Connected'), 8000));
    ok('known phone: allowed again without a touch', (await waitFor(() => M.authed, 5000)) && M.pairPrompts === prompts, M.pairPrompts + ' vs ' + prompts);
    ok('version shown again after reconnect', await waitFor(() => $('otaVer').textContent.includes('v0.4.0'), 6000));

    // forget all phones, reconnect, nobody touches the robot -> refused, "ask again" works
    $('btnUnpair').click();
    ok('"Forget all paired phones" sends UNPAIR', await waitFor(() => M.commands.includes('UNPAIR') && M.phones.length === 0));
    M.touch = 'none';
    (await navigator.bluetooth.requestDevice({})).gatt.disconnect();
    ok('disconnected', await waitFor(() => $('chipText').textContent === 'Disconnected'));
    $('btnConnect').click();
    ok('asks for a touch again', await waitFor(() => $('pairBox').style.display === 'block'));
    ok('no touch: refusal shown with "Ask again"', await waitFor(() => !$('btnPair').hidden && /didn/.test($('pairText').textContent)), $('pairText').textContent);
    ok('still locked', !M.authed);
    M.touch = 'tap';
    $('btnPair').click();
    ok('"Ask again" + touch = allowed', await waitFor(() => M.authed && $('pairBox').style.display === 'none'));

    // encrypted pairing: the number is shown in the app, the robot is tapped, the link is encrypted
    (await navigator.bluetooth.requestDevice({})).gatt.disconnect();
    await waitFor(() => $('chipText').textContent === 'Disconnected');
    M.secure = true;
    const seen = [];
    const obs = new MutationObserver(() => seen.push($('pairPin').textContent + '|' + $('pairPin').hidden));
    obs.observe($('pairBox'), { subtree: true, childList: true, characterData: true, attributes: true });
    $('btnConnect').click();
    ok('the number to compare is shown in the app', await waitFor(() => seen.some(x => x.startsWith('042 519|false'))), JSON.stringify(seen.slice(-3)));
    ok('encrypted pairing unlocks', await waitFor(() => M.authed && $('pairBox').style.display === 'none'));
    ok('"Encrypted" badge shown', await waitFor(() => $('lockChip').classList.contains('on')));
    obs.disconnect();

    // ---------------- internet control (fake broker, real MQTT + encryption code) ----------------
    $('btnDisconnect').click();
    ok('Bluetooth disconnected', await waitFor(() => $('chipText').textContent === 'Disconnected'));
    $('btnCloud').click();
    ok('connects over the internet', await waitFor(() => /^Connected.*internet/.test($('chipText').textContent)), $('chipText').textContent);
    ok('uses the public broker over secure WebSocket', /^wss:\/\/broker\.hivemq\.com:8884\/mqtt$/.test(M.brokerUrl || ''), M.brokerUrl);
    ok('robot status arrives over the internet', await waitFor(() => M.cloudCmds.includes('STATUS') && $('sCity').textContent === 'Pune'));
    [...document.querySelectorAll('#anims button')].find(b => b.dataset.name === 'love').click();
    ok('PLAY goes over the internet', await waitFor(() => M.cloudCmds.includes('PLAY love')));
    ok('Wi-Fi settings disabled over the internet', $('btnWifi').disabled && $('btnForget').disabled);
    ok('the command went over the internet, not Bluetooth', M.cloudCmds.filter(c => c === 'PLAY love').length === M.commands.filter(c => c === 'PLAY love').length);
    $('btnDisconnect').click();
    ok('internet disconnect', await waitFor(() => $('chipText').textContent === 'Disconnected'));

    // a phone without the link code: scanner opens; camera is unavailable headless, so paste the code
    localStorage.removeItem('eyebotLink');
    $('btnScan').click();
    ok('scanner opens', getComputedStyle($('scanBox')).display === 'block');
    ok('without a camera it offers pasting', await waitFor(() => /paste/i.test($('scanMsg').textContent), 10000), $('scanMsg').textContent);
    $('linkPaste').value = 'EB1.not-a-code'; $('linkPasteGo').click();
    ok('a wrong code is refused', localStorage.getItem('eyebotLink') === null && getComputedStyle($('scanBox')).display === 'block');
    $('linkPaste').value = M.linkCode; $('linkPasteGo').click();
    ok('the right code links and connects over the internet', await waitFor(() => /^Connected.*internet/.test($('chipText').textContent) && localStorage.getItem('eyebotLink') === M.linkCode));
    ok('scanner closed', getComputedStyle($('scanBox')).display === 'none');
    $('btnDisconnect').click();
  } catch (e) { ok('driver crashed', false, e && e.stack || e); }
  await fetch('/result', { method: 'POST', body: JSON.stringify(checks) });
})();
"""

result = []
got = threading.Event()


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
        elif p == "/claude/eyebot.js.sha256":
            self.send((ROOT / "docs" / "claude" / "eyebot.js.sha256").read_bytes(), "text/plain")
        elif p in ("/protocol.js", "/cloud.js", "/jsqr.js", "/update.js", "/manifest.webmanifest", "/icon.svg"):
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
    extra = ["--no-sandbox"] if os.name != "nt" else []
    proc = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--no-first-run", "--no-default-browser-check", *extra,
                             f"--user-data-dir={Path(td) / 'profile'}", f"http://127.0.0.1:{port}/?qr"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = got.wait(120)
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
    else:
        proc.kill()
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
