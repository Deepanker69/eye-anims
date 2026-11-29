"""
Runs the app's real GIF/image pipeline (ImageDecoder + canvas + converter) in headless Edge/Chrome and checks the output.
Generates a GIF with a square moving 10 px per frame, plus a PNG to test the three "fit" modes.

  python tests/test_browser_convert.py
"""
import base64
import io
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
BROWSERS = [
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
]
browser = next((b for b in BROWSERS if os.path.exists(b)), None)
if not browser:
    print("SKIP  no Edge/Chrome found")
    sys.exit(0)

# --- test media ---
frames = []
for i in range(8):
    im = Image.new("RGB", (128, 64), (0, 0, 0))
    ImageDraw.Draw(im).rectangle([8 + i * 10, 16, 8 + i * 10 + 15, 31], fill=(255, 255, 255))
    frames.append(im)
gif = io.BytesIO()
frames[0].save(gif, format="GIF", save_all=True, append_images=frames[1:], duration=100, loop=0, disposal=2)
png = io.BytesIO()
sq = Image.new("RGB", (100, 100), (255, 255, 255))   # square image -> shows the effect of fit modes in 128x64
sq.save(png, format="PNG")

b64g = base64.b64encode(gif.getvalue()).decode()
b64p = base64.b64encode(png.getvalue()).decode()

html = f"""<!doctype html><meta charset=utf-8><body><pre id=out>running</pre>
<script src="/anim.js"></script>
<script src="/convert.js"></script>
<script>
const toFile = (b64, type, name) => {{ const bin = atob(b64); const a = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) a[i] = bin.charCodeAt(i); return new File([a], name, {{ type }}); }};
const ones = f => f.reduce((s, b) => s + b.toString(2).split('1').length - 1, 0);
const cx = f => {{ let sx = 0, n = 0; for (let y = 0; y < 64; y++) for (let x = 0; x < 128; x++) if (f[y * 16 + (x >> 3)] & (0x80 >> (x & 7))) {{ sx += x; n++; }} return n ? sx / n : -1; }};
const colOn = (f, x) => {{ let c = 0; for (let y = 0; y < 64; y++) if (f[y * 16 + (x >> 3)] & (0x80 >> (x & 7))) c++; return c; }};
(async () => {{
  const out = {{}};
  try {{
    out.hasDecoder = 'ImageDecoder' in window;
    const loaded = await EyeConvert.load(toFile('{b64g}', 'image/gif', 'moving.gif'), {{ fit: 'contain' }});
    out.sourceFrames = loaded.images.length; out.kind = loaded.kind; out.durations = loaded.durations;
    const r = EyeConvert.convert(loaded, {{ dither: 'none', threshold: 128, delay: 0, maxFrames: 120 }});
    out.frames = r.frames.length; out.delay = r.delay;
    out.centroids = r.frames.map(cx).map(v => Math.round(v * 10) / 10);
    out.whitePixels = r.frames.map(ones);
    const blob = EyeAnim.encodeAnim(r.frames, r.delay);
    const back = EyeAnim.decodeAnim(blob);
    out.roundTrip = back.frames.length === r.frames.length && back.delay === r.delay;
    const few = EyeConvert.convert(loaded, {{ dither: 'floyd', delay: 0, maxFrames: 4 }});
    out.limited = few.frames.length; out.limitedDelay = few.delay;
    const slow = EyeConvert.convert(loaded, {{ dither: 'none', delay: 200, maxFrames: 120 }});
    out.slowFrames = slow.frames.length;

    const still = {{}};
    for (const fit of ['contain', 'cover', 'stretch']) {{
      const l = await EyeConvert.load(toFile('{b64p}', 'image/png', 'sq.png'), {{ fit }});
      const f = EyeConvert.convert(l, {{ dither: 'none', threshold: 128 }}).frames[0];
      still[fit] = {{ kind: l.kind, frames: 1, leftCol: colOn(f, 2), midCol: colOn(f, 64), pixels: ones([...f]) }};
    }}
    out.still = still;
  }} catch (e) {{ out.error = String(e && e.message || e); }}
  document.getElementById('out').textContent = 'done';
  await fetch('/result', {{ method: 'POST', body: JSON.stringify(out) }});
}})();
</script>"""

import http.server
import threading

result = {}
got = threading.Event()


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        files = {"/harness.html": (html.encode(), "text/html"),
                 "/anim.js": ((ROOT / "docs" / "app" / "anim.js").read_bytes(), "text/javascript"),
                 "/convert.js": ((ROOT / "docs" / "app" / "convert.js").read_bytes(), "text/javascript")}
        if self.path in files:
            body, ctype = files[self.path]
            self.send_response(200); self.send_header("Content-Type", ctype + "; charset=utf-8")
            self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
        else:
            self.send_response(404); self.end_headers()

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        result.update(json.loads(self.rfile.read(n) or b"{}"))
        self.send_response(200); self.end_headers(); self.wfile.write(b"ok")
        got.set()


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as td:
    cmd = [browser, "--headless=new", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
           f"--user-data-dir={Path(td) / 'profile'}", f"http://127.0.0.1:{port}/harness.html"]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = got.wait(90)
    subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True); import time; time.sleep(1.5)
srv.shutdown()
if not ok:
    print("FAIL  the page never reported a result")
    sys.exit(1)
res = result
print("   browser result:", json.dumps(res)[:400])

passed = failed = 0


def check(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print("PASS ", name)
    else:
        failed += 1
        print("FAIL ", name, extra)


check("no error in the browser", "error" not in res, res.get("error"))
check("ImageDecoder is available (animated GIFs work)", res.get("hasDecoder") is True)
check("GIF decoded to all 8 frames", res.get("sourceFrames") == 8, res.get("sourceFrames"))
check("treated as animated", res.get("kind") == "animated", res.get("kind"))
check("frame durations read from the GIF (~100 ms)", all(90 <= d <= 110 for d in res.get("durations", [0])), res.get("durations"))
check("converted to 8 frames at 100 ms", res.get("frames") == 8 and res.get("delay") == 100, (res.get("frames"), res.get("delay")))
c = res.get("centroids", [])
check("the square moves right ~10 px per frame",
      len(c) == 8 and all(abs((c[i + 1] - c[i]) - 10) < 1.5 for i in range(7)), c)
check("square lands where it was drawn (16x16 = 256 px)", all(abs(w - 256) < 30 for w in res.get("whitePixels", [0])), res.get("whitePixels"))
check("encode/decode round trip inside the browser", res.get("roundTrip") is True)
check("max-frames limit respected and delay stretched", res.get("limited") == 4 and res.get("limitedDelay") == 200, (res.get("limited"), res.get("limitedDelay")))
check("slower delay drops frames (200 ms -> 4 frames)", res.get("slowFrames") == 4, res.get("slowFrames"))
st = res.get("still", {})
check("PNG loads as a still image", all(st.get(k, {}).get("kind") == "still" for k in ("contain", "cover", "stretch")), st)
check("fit 'contain' leaves black bars on the sides", st.get("contain", {}).get("leftCol") == 0 and st.get("contain", {}).get("midCol", 0) > 55, st.get("contain"))
check("fit 'cover' fills the whole frame", st.get("cover", {}).get("leftCol", 0) > 55, st.get("cover"))
check("fit 'stretch' fills the whole frame", st.get("stretch", {}).get("leftCol", 0) > 55, st.get("stretch"))
print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
