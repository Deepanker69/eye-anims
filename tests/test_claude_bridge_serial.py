"""
Claude Code -> EyeBot bridge on the real robot (firmware >= 0.13.0, Wi-Fi up, node): tools/eyebot_claude.js
sends plan usage from a Claude Code status line and asks the robot for permission; a finger is simulated with
TAP / HOLD over the USB cable (the bridge itself talks to the robot only over the internet link).
Uses a temporary HOME so the real ~/.eyebot link file is not touched.

  python tests/test_claude_bridge_serial.py COM9
"""
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_cloud_games_serial import Dev, check  # noqa: E402
import test_cloud_games_serial as T  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
TOOL = str(ROOT / "tools" / "eyebot_claude.js")
PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"


def main():
    d = Dev(PORT)
    for _ in range(5):
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    d.cmd("SET sleep 0", "OK sleep")
    night = d.status().get("night", "1")
    d.cmd("SET night 0", "OK night")
    r = d.cmd("CLOUD", "CLOUD")
    code = r.split("code=", 1)[1].strip() if r and "code=" in r else ""
    home = tempfile.mkdtemp()
    env = dict(os.environ, HOME=home, USERPROFILE=home)
    run = lambda args, inp="", e=env, t=150: subprocess.run(["node", TOOL] + args, input=inp, capture_output=True, text=True, encoding="utf-8", env=e, timeout=t)
    try:
        p = run(["statusline"], json.dumps({"model": {"display_name": "Opus"}}))
        check("status line works without a link (no robot)", p.returncode == 0 and p.stdout.strip() == "Opus", p.stdout + p.stderr)
        check("link code saved", run(["link", code]).returncode == 0)

        now = int(time.time())
        sl = {"model": {"display_name": "Opus"}, "rate_limits": {"five_hour": {"used_percentage": 42.4, "resets_at": now + 3600},
                                                                   "seven_day": {"used_percentage": 13, "resets_at": now + 300000}}}
        t0 = time.time()
        p = run(["statusline"], json.dumps(sl))
        check("status line prints usage and returns at once", p.stdout.strip() == "Opus · session 42% · week 13% · 🤖✋" and time.time() - t0 < 3,
              f"{p.stdout!r} {time.time() - t0:.1f}s")
        ev = d.wait(lambda l: l.startswith("OK claude"), 25)
        check("usage arrives on the robot over the internet", ev == "OK claude 42 13", ev)
        st = d.status()
        check("STATUS claude=42,13,<age>", st.get("claude", "").startswith("42,13,"), st.get("claude"))
        p = run(["statusline"], json.dumps(sl))
        check("unchanged usage is not sent again", d.wait(lambda l: l.startswith("OK claude"), 8) is None)
        sl["rate_limits"]["five_hour"]["used_percentage"] = 96
        run(["statusline"], json.dumps(sl))
        ev = d.wait(lambda l: l.startswith("EVT notify=msg app=Claude"), 25)
        check("96 % -> alert on the robot", ev is not None and "96%" in ev, ev)
        time.sleep(1); d.send("TAP"); time.sleep(1)

        ask = json.dumps({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "npm run build && git push"}})
        for finger, want in (("HOLD", "allow"), ("TAP", "deny")):
            res = {}
            th = threading.Thread(target=lambda: res.update(p=run(["permission"], ask)))
            th.start()
            ev = d.wait(lambda l: l == "EVT mode=ask", 30)
            check(f"question shown on the robot ({want})", ev is not None)
            time.sleep(1.0)
            d.send(finger)
            th.join(60)
            out = res.get("p").stdout if res.get("p") else ""
            try:
                dec = json.loads(out)["hookSpecificOutput"]["decision"]["behavior"]
            except Exception:
                dec = None
            check(f"{finger} on the robot -> Claude Code gets '{want}'", dec == want, out)
            time.sleep(1.5)

        res = {}
        e2 = dict(env, EYEBOT_ASK_WAIT_MS="6000")
        th = threading.Thread(target=lambda: res.update(p=run(["permission"], ask, e2)))
        th.start()
        d.wait(lambda l: l == "EVT mode=ask", 30)
        th.join(60)
        check("no answer -> no decision (the normal prompt shows)", res.get("p") is not None and res["p"].stdout.strip() == "", res.get("p") and res["p"].stdout)
        ev = d.wait(lambda l: l.startswith("EVT ask="), 10)
        check("and the question is closed on the robot", ev is not None and ev.endswith("cancel"), ev)

        run(["ask", "off"])
        p = run(["permission"], ask)
        check("approvals switched off -> no decision, instantly", p.stdout.strip() == "", p.stdout)
        run(["ask", "on"])
        e3 = dict(env, HOME=tempfile.mkdtemp())
        e3["USERPROFILE"] = e3["HOME"]
        p = run(["permission"], ask, e3)
        check("not linked -> no decision, instantly", p.stdout.strip() == "" and p.returncode == 0, p.stdout)
    finally:
        d.cmd(f"SET night {night}", "OK night")
        d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
