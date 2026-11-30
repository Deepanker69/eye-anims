#!/usr/bin/env python3
"""Build the cloud game library: games/*.es -> docs/games/<id>.eyg + docs/games/index.json

    python tools/build_games.py            # build everything, write the catalog
    python tools/build_games.py --check    # only verify docs/games is up to date (for CI / before pushing)
    python tools/build_games.py --preview  # also write docs/games/<id>.png (screen after a short scripted play)

The robot reads index.json, shows every game whose `fw` is <= its firmware version, and downloads the .eyg only
when the game is picked (checked against size + sha256). Bump MIN_FW when a game needs a newer firmware feature.
"""
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import eyescript as es  # noqa: E402

SRC = ROOT / "games"
OUT = ROOT / "docs" / "games"
MIN_FW = "0.7.0"          # first firmware with the EyeScript VM
ORDER = ["stack", "heli", "snake"]   # menu order; games not listed here follow alphabetically


def build():
    games, blobs = [], {}
    sources = sorted(SRC.glob("*.es"), key=lambda p: (ORDER.index(p.stem) if p.stem in ORDER else 99, p.stem))
    for p in sources:
        gid = p.stem
        if not (gid == gid.lower() and 1 <= len(gid) <= 12 and gid.replace("_", "").replace("-", "").isalnum()):
            sys.exit(f"{p.name}: game id (file name) must be 1-12 lowercase letters/digits/-/_")
        if gid in ("flappy", "dino"):
            sys.exit(f"{p.name}: '{gid}' is a built-in game name")
        try:
            data = es.compile_source(p.read_text(encoding="utf-8"), gid)
        except es.CompileError as e:
            sys.exit(f"{p.name}: {e}")
        title = es.load(data).title
        if "," in title or ":" in title:
            sys.exit(f"{p.name}: the title may not contain ',' or ':'")
        blobs[gid] = data
        games.append({"id": gid, "title": title, "file": f"{gid}.eyg", "size": len(data),
                      "sha256": hashlib.sha256(data).hexdigest(), "format": es.FORMAT_VERSION, "fw": MIN_FW})
    catalog = {"v": 1, "games": games}
    return catalog, blobs


def main(argv):
    catalog, blobs = build()
    text = json.dumps(catalog, indent=1) + "\n"
    if "--check" in argv:
        bad = []
        if not (OUT / "index.json").exists() or (OUT / "index.json").read_text() != text:
            bad.append("index.json")
        for gid, data in blobs.items():
            f = OUT / f"{gid}.eyg"
            if not f.exists() or f.read_bytes() != data:
                bad.append(f.name)
        extra = {p.name for p in OUT.glob("*.eyg")} - {f"{g}.eyg" for g in blobs}
        bad += sorted(f"{n} (no source)" for n in extra)
        if bad:
            sys.exit("docs/games is out of date: " + ", ".join(bad) + "  -> run python tools/build_games.py")
        print(f"docs/games is up to date ({len(blobs)} games)")
        return
    OUT.mkdir(parents=True, exist_ok=True)
    for gid, data in blobs.items():
        (OUT / f"{gid}.eyg").write_bytes(data)
    for p in OUT.glob("*.eyg"):
        if p.stem not in blobs:
            p.unlink()
    (OUT / "index.json").write_text(text, newline="\n")
    for g in catalog["games"]:
        print(f"{g['id']:12s} {g['title']:16s} {g['size']:6d} bytes")
    if "--preview" in argv:
        for gid, data in blobs.items():
            vm = es.VM(data)
            vm.rng = 7
            st = vm.start()
            for f in range(90):
                st = vm.step(int(f % 12 == 0), int(f % 5 < 2))
                if st == "gameover":
                    break
            vm.screen.png(str(OUT / f"{gid}.png"))
        print("previews written")


if __name__ == "__main__":
    main(sys.argv[1:])
