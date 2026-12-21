#!/usr/bin/env python3
"""Write the ESP Web Tools manifest.json for the factory image.

Usage: python scripts/make_manifest.py --version 2.0.0 --out dist/manifest.json
       python scripts/make_manifest.py --version 2.0.0 --factory xrp-ticker-v4-factory.bin --out dist/manifest-v4.json
"""
import argparse
import json
import os


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--factory", default="xrp-ticker-factory.bin", help="factory image file name, next to the manifest")
    ap.add_argument("--name", default="XRP Ticker")
    a = ap.parse_args()
    version = a.version[1:] if a.version.startswith("v") else a.version
    manifest = {
        "name": a.name,
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [
            {
                "chipFamily": "ESP32-S3",
                "parts": [{"path": a.factory, "offset": 0}],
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
