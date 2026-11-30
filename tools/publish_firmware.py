#!/usr/bin/env python3
"""
Sign a firmware build and publish it for over-the-air updates.

  python tools/publish_firmware.py <app.bin> <version> [--manifest firmware/manifest.json]

  <app.bin>  the application image (Arduino IDE: Sketch > Export Compiled Binary -> eye_hub.ino.bin;
             NOT the ".merged.bin"). <version> must equal FW_VERSION in firmware/eye_hub/config.h, e.g. 0.4.1

Writes docs/firmware/eye_hub-<version>.bin and the manifest (sha256 + ECDSA P-256 signature).
The private key lives in tools/keys/ota_private.pem (git-ignored: keep a backup, never publish it).
Then commit and push: GitHub Pages serves it, and the boards pick it up automatically.
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parent.parent
KEY = ROOT / "tools" / "keys" / "ota_private.pem"
DOCS = ROOT / "docs"
sys.path.insert(0, str(Path(__file__).resolve().parent))
from fw_size_check import slot_bytes, OLD_SLOT  # noqa: E402  (slot size read from firmware/eye_hub/partitions.csv)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bin")
    ap.add_argument("version")
    ap.add_argument("--manifest", default="firmware/manifest.json", help="path under docs/ (default firmware/manifest.json)")
    ap.add_argument("--keep", type=int, default=1, help="old .bin files to keep next to the new one")
    ap.add_argument("--force", action="store_true", help="skip the config.h version warning (used for test builds)")
    a = ap.parse_args()

    if not re.fullmatch(r"\d+\.\d+\.\d+", a.version):
        sys.exit("version must look like 1.2.3")
    data = Path(a.bin).read_bytes()
    if data[:1] != b"\xe9":
        sys.exit("this does not look like an ESP32 application image (first byte should be 0xE9). Use the plain .bin, not .merged.bin")
    if len(data) > slot_bytes():
        sys.exit(f"image is {len(data)} bytes but the update slot holds {slot_bytes()}")
    if len(data) > OLD_SLOT:
        print(f"warning: {len(data)} bytes no longer fits robots on the old 1.5 MB layout (they refuse it safely)", file=sys.stderr)
    if f'"{a.version}"' not in (ROOT / "firmware" / "eye_hub" / "config.h").read_text() and not a.force:
        print(f"warning: config.h FW_VERSION is not {a.version}; the board would think it is a different version", file=sys.stderr)

    priv = serialization.load_pem_private_key(KEY.read_bytes(), None)
    sig = priv.sign(data, ec.ECDSA(hashes.SHA256()))
    priv.public_key().verify(sig, data, ec.ECDSA(hashes.SHA256()))  # sanity: must verify with the matching public key

    fw_dir = DOCS / "firmware"
    fw_dir.mkdir(parents=True, exist_ok=True)
    name = f"eye_hub-{a.version}.bin"
    (fw_dir / name).write_bytes(data)
    manifest = {
        "version": a.version,
        "bin": f"firmware/{name}",
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "sig": sig.hex(),
    }
    mpath = DOCS / a.manifest
    mpath.parent.mkdir(parents=True, exist_ok=True)
    mpath.write_text(json.dumps(manifest, indent=2) + "\n")

    # prune old binaries (keep the newest few by version)
    def ver_key(p):
        m = re.search(r"eye_hub-(\d+)\.(\d+)\.(\d+)\.bin$", p.name)
        return tuple(int(x) for x in m.groups()) if m else (0, 0, 0)
    bins = sorted((p for p in fw_dir.glob("eye_hub-*.bin")), key=ver_key, reverse=True)
    for old in bins[a.keep + 1:]:
        old.unlink()
    print(f"published {name}: {len(data)} bytes, sha256 {manifest['sha256'][:16]}..., manifest {mpath.relative_to(ROOT)}")
    print("next: git add docs/firmware && git commit && git push")


if __name__ == "__main__":
    main()
