#!/usr/bin/env python3
"""Sign the app images and write the version file tickers read (update.json).

The private key comes from env XRPT_SIGNING_KEY (PEM) and is never printed. Every signature
is checked against the public key in src/update_key.h, so a release signed with the wrong key
fails here instead of on people's tickers. Needs openssl.

Usage: python scripts/sign_release.py --version 2.10.0 --dist dist
"""
import argparse
import base64
import json
import os
import re
import subprocess
import sys
import tempfile

IMAGES = {"v3": "xrp-ticker-app.bin", "v4": "xrp-ticker-v4-app.bin"}


def public_key(header="src/update_key.h"):
    with open(header, encoding="ascii") as f:
        parts = re.findall(r'"((?:[^"\\]|\\.)*)"', f.read().split("XRPT_UPDATE_KEY[] =", 1)[-1])
    pem = "".join(parts).replace("\\n", "\n")
    if "BEGIN PUBLIC KEY" not in pem:
        sys.exit("sign_release: no public key in %s" % header)
    return pem


def sign(image, key_path, pub_path):
    sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", key_path, image],
                         check=True, capture_output=True).stdout
    # Closed before openssl reads it: Windows cannot open a file twice.
    sig_path = key_path + ".sig"
    with open(sig_path, "wb") as s:
        s.write(sig)
    ok = subprocess.run(["openssl", "dgst", "-sha256", "-verify", pub_path, "-signature", sig_path, image],
                        capture_output=True).returncode == 0
    if not ok:
        sys.exit("sign_release: XRPT_SIGNING_KEY does not match the public key in src/update_key.h")
    return base64.b64encode(sig).decode()


def write_version_file(version, dist, private_pem, public_pem):
    boards = {}
    with tempfile.TemporaryDirectory() as d:
        key_path, pub_path = os.path.join(d, "key.pem"), os.path.join(d, "pub.pem")
        with open(os.open(key_path, os.O_WRONLY | os.O_CREAT, 0o600), "w") as f:
            f.write(private_pem.strip() + "\n")
        with open(pub_path, "w") as f:
            f.write(public_pem)
        for board, name in IMAGES.items():
            image = os.path.join(dist, name)
            boards[board] = {"file": name, "size": os.path.getsize(image), "sig": sign(image, key_path, pub_path)}
    with open(os.path.join(dist, "update.json"), "w", encoding="ascii", newline="\n") as f:
        json.dump({"version": version, "boards": boards}, f, separators=(",", ":"))
        f.write("\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True)
    ap.add_argument("--dist", default="dist")
    a = ap.parse_args()
    private = os.environ.get("XRPT_SIGNING_KEY", "")
    if not private.strip():
        sys.exit("sign_release: XRPT_SIGNING_KEY is not set")
    write_version_file(a.version, a.dist, private, public_key())
    print("sign_release: wrote %s/update.json for %s" % (a.dist, a.version))


if __name__ == "__main__":
    main()
