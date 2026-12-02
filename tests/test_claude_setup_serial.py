"""
One-command Claude Code setup (docs/claude/eyebot.js) against the real robot (firmware >= 0.15.0, Wi-Fi up, node):
install / reinstall / status / usage from two computers / approval / uninstall, in throw-away home folders that
already contain someone else's status line and hooks (they must survive). The real ~/.claude is not touched.

  python tests/test_claude_setup_serial.py COM9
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
BUNDLE = str(ROOT / "docs" / "claude" / "eyebot.js")
PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
THEIRS_SL = {"type": "command", "command": "my-own-statusline.sh"}
THEIRS_HOOK = {"matcher": "Bash", "hooks": [{"type": "command", "command": "my-audit-hook.sh"}]}


def home():
    h = Path(tempfile.mkdtemp())
    (h / ".claude").mkdir()
    (h / ".claude" / "settings.json").write_text(json.dumps({"model": "opus", "statusLine": THEIRS_SL, "hooks": {"PermissionRequest": [THEIRS_HOOK]}}))
    return h


def run(h, args, inp="", script=BUNDLE, env_extra=None):
    env = dict(os.environ, HOME=str(h), USERPROFILE=str(h), **(env_extra or {}))
    return subprocess.run(["node", script] + args, input=inp, capture_output=True, text=True, encoding="utf-8", env=env, timeout=150)


def settings(h):
    return json.loads((h / ".claude" / "settings.json").read_text())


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
    a, b = home(), home()
    try:
        p = run(a, ["install", "EB1.not-a-code"])
        check("a wrong code is refused, nothing changed", p.returncode == 1 and settings(a)["statusLine"] == THEIRS_SL, p.stderr)

        p = run(a, ["install", code, "--name", "TestPC"])
        ev = d.wait(lambda l: l.startswith("EVT notify=msg app=Claude"), 20)
        check("install works and says the robot answered", p.returncode == 0 and "the robot answered" in p.stdout, p.stdout + p.stderr)
        check("robot shows 'TestPC connected'", ev is not None and "TestPC connected" in ev, ev)
        time.sleep(1); d.send("TAP")
        s = settings(a)
        mine = [h for g in s["hooks"]["PermissionRequest"] for h in g["hooks"] if "eyebot.js" in h["command"]]
        check("status line + permission hook installed (timeout 120 s)", "eyebot.js" in s["statusLine"]["command"] and len(mine) == 1 and mine[0]["timeout"] == 120, s)
        check("their hook and other settings are kept", THEIRS_HOOK in s["hooks"]["PermissionRequest"] and s["model"] == "opus")
        check("the script copied itself to ~/.eyebot", (a / ".eyebot" / "eyebot.js").exists())
        check("a backup of the settings was kept", any(f.name.startswith("settings.json.bak-eyebot-") for f in (a / ".claude").iterdir()))

        for _ in range(4):
            run(a, ["install", code, "--name", "TestPC"])
        s = settings(a)
        mine = [h for g in s["hooks"]["PermissionRequest"] for h in g["hooks"] if "eyebot.js" in h["command"]]
        backups = [f for f in (a / ".claude").iterdir() if f.name.startswith("settings.json.bak-eyebot-")]
        check("installing again does not duplicate the hook", len(mine) == 1, len(mine))
        check("at most 3 backups are kept", len(backups) <= 3, len(backups))
        d.wait(lambda l: False, 3)

        p = run(a, ["status"])
        check("status: linked, installed, robot online", all(x in p.stdout for x in ("linked        : yes", "status line   : installed", "approvals     : installed, on", "online")), p.stdout)

        # usage from two computers (the installed copy is what Claude Code runs)
        installed = str(a / ".eyebot" / "eyebot.js")
        now = int(time.time())
        sl = {"model": {"display_name": "Opus"}, "rate_limits": {"five_hour": {"used_percentage": 37, "resets_at": now + 3600}, "seven_day": {"used_percentage": 11, "resets_at": now + 300000}}}
        run(a, ["statusline"], json.dumps(sl), script=installed)
        ev = d.wait(lambda l: l.startswith("OK claude"), 25)
        check("usage from TestPC arrives with its name", ev == "OK claude 37 11 TestPC", ev)
        run(b, ["install", code, "--name", "Laptop2"])
        d.wait(lambda l: l.startswith("EVT notify="), 20); time.sleep(1); d.send("TAP")
        sl["rate_limits"]["five_hour"]["used_percentage"] = 5
        run(b, ["statusline"], json.dumps(sl), script=str(b / ".eyebot" / "eyebot.js"))
        ev = d.wait(lambda l: l.startswith("OK claude"), 25)
        check("usage from a second computer is kept separately", ev == "OK claude 5 11 Laptop2", ev)
        st = d.status()
        check("STATUS: 2 sources, newest is Laptop2", st.get("claudes") == "2" and st.get("claude", "").endswith(",Laptop2"), st.get("claude"))
        d.cmd("MENU", "OK menu"); d.wait(lambda l: l == "EVT mode=menu", 5); time.sleep(0.4)
        for _ in range(4):
            d.send("TAP"); time.sleep(0.45)
        d.send("HOLD"); d.wait(lambda l: l == "EVT mode=claude", 5); time.sleep(0.6)
        d.send("TAP")
        check("Claude screen: tap flips to the other computer", d.wait(lambda l: l.startswith("EVT claude_page="), 5) == "EVT claude_page=1")
        d.cmd("EYES", "OK eyes")

        # an approval through the installed hook, labelled with the computer's name
        ask = json.dumps({"hook_event_name": "PermissionRequest", "tool_name": "Bash", "tool_input": {"command": "npm test"}})
        res = {}
        th = threading.Thread(target=lambda: res.update(p=run(a, ["permission"], ask, script=installed)))
        th.start()
        ev = d.wait(lambda l: l.startswith("OK ask "), 30)
        time.sleep(1.0); d.send("HOLD"); th.join(60)
        out = res["p"].stdout if res.get("p") else ""
        check("hold on the robot -> allow", '"behavior":"allow"' in out, out)

        p = run(a, ["uninstall"])
        s = settings(a)
        check("uninstall: their status line is back", s.get("statusLine") == THEIRS_SL, s.get("statusLine"))
        check("uninstall: only our hook removed", s["hooks"]["PermissionRequest"] == [THEIRS_HOOK], s["hooks"])
        check("uninstall: link code deleted", not (a / ".eyebot" / "link").exists())

        bad = home()
        (bad / ".claude" / "settings.json").write_text("{ broken json")
        p = run(bad, ["install", code])
        check("broken settings.json: refused, file untouched", p.returncode == 1 and (bad / ".claude" / "settings.json").read_text() == "{ broken json", p.stderr)
        p = run(bad, ["statusline"], "not json")
        check("hooks never fail Claude Code (bad input -> exit 0)", p.returncode == 0)
    finally:
        run(b, ["uninstall"])
        d.cmd(f"SET night {night}", "OK night")
        d.cmd("SET sleep 30", "OK sleep")
    print(f"\n{T.passed} passed, {T.failed} failed")
    sys.exit(1 if T.failed else 0)


if __name__ == "__main__":
    main()
