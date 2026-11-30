"""
Settings for the hardware tests that must not be published (your Wi-Fi). Copy tests/test_settings.example.json to
tests/test_settings.json (git-ignored) and fill it in.
"""
import json
from pathlib import Path

FILE = Path(__file__).resolve().parent / "test_settings.json"


def wifi_creds():
    if not FILE.exists():
        raise SystemExit(f"missing {FILE.name}: copy test_settings.example.json to test_settings.json and fill in your Wi-Fi")
    d = json.loads(FILE.read_text())
    return d["wifi_ssid"], d["wifi_pass"]
