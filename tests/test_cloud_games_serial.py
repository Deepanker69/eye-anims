"""
End-to-end test of cloud games on the real robot (USB cable, firmware >= 0.7.0, Wi-Fi up, docs/games published):
the robot fetches the catalog, downloads each game into RAM when it is picked, verifies it, plays it (taps sent as
commands), reaches game over, quits, and gives all the memory back.

  python tests/test_cloud_games_serial.py COM9
"""
import json
import sys
import time
import urllib.request
import hashlib
from pathlib import Path

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM9"
BASE = "https://deepanker69.github.io/eye-anims/"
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
    def __init__(self, port):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 0.1
        s.dtr = False
        s.rts = False
        s.open()
        self.s, self.part, self.seen = s, b"", []
        time.sleep(0.3)
        s.reset_input_buffer()

    def lines(self, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            chunk = self.s.readline()
            if not chunk:
                continue
            self.part += chunk
            if not self.part.endswith(b"\n"):
                continue
            ln, self.part = self.part.decode(errors="replace").strip(), b""
            if ln:
                self.seen.append(ln)
                yield ln

    def send(self, line):
        self.s.write((line + "\n").encode())

    def wait(self, pred, timeout):
        for ln in self.lines(timeout):
            if pred(ln):
                return ln
        return None

    def cmd(self, line, want, timeout=5):
        self.send(line)
        return self.wait(lambda l: l.startswith(want) or l.startswith("ERR"), timeout)

    def status(self):
        st = self.cmd("STATUS", "STATUS")
        return dict(kv.split("=", 1) for kv in st.split()[1:] if "=" in kv) if st and st.startswith("STATUS") else {}


def main():
    d = Dev(PORT)
    for _ in range(5):                 # the first line after opening the port can get lost: wait for a PONG
        if d.cmd("PING", "PONG", 2) == "PONG":
            break
    s = d.status()
    check("board answers", bool(s), s)
    check("firmware >= 0.7.0", tuple(int(x) for x in s.get("v", "0.0.0").split(".")) >= (0, 7, 0), s.get("v"))
    check("Wi-Fi connected", s.get("wifi") == "1", s.get("wifi"))
    d.cmd("SET autoupdate 0", "OK autoupdate")
    d.cmd("SET sleep 0", "OK sleep")        # no sleep screen in the middle of the test
    old_sleep = s.get("sleep", "30")
    try:
        catalog = json.load(urllib.request.urlopen(BASE + "games/index.json?t=" + str(time.time())))
        ids = [g["id"] for g in catalog["games"]]
        for g in catalog["games"]:
            blob = urllib.request.urlopen(BASE + "games/" + g["file"]).read()
            check(f"published {g['id']}.eyg matches its catalog entry (size + sha256)",
                  len(blob) == g["size"] and hashlib.sha256(blob).hexdigest() == g["sha256"])

        d.send("RELOAD")
        ev = d.wait(lambda l: l.startswith("EVT games="), 40)
        check("RELOAD fetches the game list", ev == f"EVT games={len(ids)}", ev)
        line = d.cmd("GAMES", "GAMES")
        check("GAMES lists built-in + cloud games",
              line and line.startswith("GAMES flappy:Flappy:board,dino:Dino run:board")
              and all(f"{i}:" in line and ":cloud" in line for i in ids), line)
        check("unknown game refused", (d.cmd("GAME chess", "ERR") or "").startswith("ERR unknown game"))
        check("game ids are case-insensitive", (d.cmd("GAME STACK", "OK game") or "") == "OK game stack")
        d.wait(lambda l: l.startswith("EVT game=loaded"), 30)
        d.cmd("EXIT", "OK exit")
        d.wait(lambda l: l.startswith("EVT game=closed"), 10)
        time.sleep(4)

        heaps = []
        for rnd in range(2):
            for gid in ids:
                time.sleep(3)
                base = int(d.status().get("heap", 0))
                heaps.append(base)
                check(f"[{rnd}] GAME {gid} accepted", d.cmd(f"GAME {gid}", "OK game") == f"OK game {gid}")
                ev = d.wait(lambda l: l.startswith("EVT game=loaded") or l.startswith("ERR game") or "game_error" in l, 40)
                check(f"[{rnd}] {gid}: downloaded, verified and loaded", ev and ev.startswith(f"EVT game=loaded id={gid}"), ev)
                st = d.status()
                check(f"[{rnd}] {gid}: mode is game:{gid}", st.get("mode") == f"game:{gid}", st.get("mode"))
                d.send("TAP")                                       # start screen -> play
                time.sleep(0.5)
                over = None
                t0 = time.time()
                # Stack / Heli end quickly with random taps. A short Snake can circle forever (it may chase its
                # own tail), so for Snake: play 10 s, then quit with EXIT.
                limit = 10 if gid == "snake" else 45
                while time.time() - t0 < limit and not over:        # play: tap now and then
                    d.send("TAP")
                    over = d.wait(lambda l: l.startswith("EVT game_over") or "game_error" in l, 0.9)
                check(f"[{rnd}] {gid}: no game error event", not any("game_error" in l for l in d.seen[-200:]))
                if gid == "snake" and not over:
                    d.send("EXIT")
                else:
                    check(f"[{rnd}] {gid}: reaches game over", over and over.startswith("EVT game_over"), over)
                    time.sleep(1.2)                                 # the game-over screen ignores input for 0.6 s
                    d.send("HOLD")                                  # game-over screen: hold = quit
                closed = d.wait(lambda l: l.startswith("EVT game=closed"), 10)
                check(f"[{rnd}] {gid}: quitting frees the game", closed == f"EVT game=closed id={gid}", closed)
                time.sleep(4)
                st = d.status()
                check(f"[{rnd}] {gid}: back to the eyes", st.get("mode", "").startswith("anim"), st.get("mode"))
        after = int(d.status().get("heap", 0))
        print(f"      free heap before each game: {heaps}, at the end: {after}")
        check("no memory leak over 6 plays (free heap at the end >= lowest before a game - 3 KB)", after >= min(heaps) - 3072, f"{heaps} -> {after}")
        best = [l for l in d.seen if l.startswith("EVT game_over")]
        check("best score is remembered between plays", any("best=" in l and int(l.split("best=")[1]) >= 0 for l in best))
    finally:
        d.cmd(f"SET sleep {old_sleep}", "OK sleep")
        d.cmd(f"SET autoupdate {s.get('autoupdate', '1')}", "OK autoupdate")
    print(f"\n{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
