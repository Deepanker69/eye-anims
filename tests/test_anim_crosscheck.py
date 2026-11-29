"""
Cross-check: files produced by the browser-side JS encoder must decode with the Python converter
(tools/convert.py), and Python's output must decode with the JS decoder. Needs node on PATH.

  python tests/test_anim_crosscheck.py
"""
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import convert  # noqa: E402

rnd = random.Random(99)
frames = []
for k in range(9):
    f = bytearray(1024)
    if k % 3:  # some busy, some sparse frames
        for _ in range(rnd.randint(5, 600)):
            f[rnd.randrange(1024)] = rnd.randrange(1, 256)
    frames.append(bytes(f))
frames.append(frames[-1])
delay = 73

with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    (td / "frames.json").write_text(json.dumps([list(f) for f in frames]))
    py_blob = convert.encode(frames, delay)
    (td / "py.anim").write_bytes(py_blob)
    js = r"""
const fs = require('fs'); const A = require(process.argv[1]);
const dir = process.argv[2];
const frames = JSON.parse(fs.readFileSync(dir + '/frames.json')).map(a => Uint8Array.from(a));
fs.writeFileSync(dir + '/js.anim', Buffer.from(A.encodeAnim(frames, 73)));
const back = A.decodeAnim(fs.readFileSync(dir + '/py.anim'));
const ok = back.delay === 73 && back.frames.length === frames.length && back.frames.every((f, i) => Buffer.from(f).equals(Buffer.from(frames[i])));
console.log(ok ? 'JS_DECODES_PYTHON_OK' : 'JS_DECODE_MISMATCH');
"""
    r = subprocess.run(["node", "-e", js, str(ROOT / "docs" / "app" / "anim.js"), str(td)], capture_output=True, text=True)
    print(r.stdout.strip(), r.stderr.strip())
    ok1 = "JS_DECODES_PYTHON_OK" in r.stdout
    js_blob = (td / "js.anim").read_bytes()
    back, back_delay = convert.decode(js_blob)
    ok2 = back == frames and back_delay == delay
    ok3 = js_blob == py_blob
print("PASS  JS decoder reads Python-encoded files" if ok1 else "FAIL  JS decoder reads Python-encoded files")
print("PASS  Python decoder reads JS-encoded files" if ok2 else "FAIL  Python decoder reads JS-encoded files")
print("PASS  both encoders produce identical bytes" if ok3 else "FAIL  encoders differ")
sys.exit(0 if (ok1 and ok2 and ok3) else 1)
