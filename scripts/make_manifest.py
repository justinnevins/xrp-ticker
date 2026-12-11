#!/usr/bin/env python3
"""Write the ESP Web Tools manifest.json for the factory image.

Usage: python scripts/make_manifest.py --version 2.0.0 --out dist/manifest.json
"""
import argparse
import json
import os


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    version = a.version[1:] if a.version.startswith("v") else a.version
    manifest = {
        "name": "XRP Ticker",
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [
            {
                "chipFamily": "ESP32-S3",
                "parts": [{"path": "xrp-ticker-factory.bin", "offset": 0}],
            }
        ],
    }
    d = os.path.dirname(a.out)
    if d:
        os.makedirs(d, exist_ok=True)
    with open(a.out, "w", encoding="ascii", newline="\n") as f:
        json.dump(manifest, f, separators=(",", ":"))
        f.write("\n")


if __name__ == "__main__":
    main()
