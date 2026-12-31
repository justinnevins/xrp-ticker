#!/usr/bin/env python3
"""Build the factory image.

Runs esptool merge-bin over the PlatformIO build output and writes
<out>/xrp-ticker-factory.bin; also copies firmware.bin to <out>/xrp-ticker-app.bin.

Usage: python scripts/merge_image.py [--build-dir .pio/build/heltec_v3] [--out dist]
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys

# Offsets for ESP32-S3 with default_8MB.csv (checked against the partition table in CI).
BOOTLOADER = 0x0
PARTITIONS = 0x8000
BOOT_APP0 = 0xE000
APP = 0x10000


def find_boot_app0():
    home = os.environ.get("PLATFORMIO_CORE_DIR") or os.path.join(os.path.expanduser("~"), ".platformio")
    pats = [
        os.path.join(home, "packages", "framework-arduinoespressif32*", "tools", "partitions", "boot_app0.bin"),
        os.path.join(home, "packages", "framework-arduinoespressif32*", "**", "boot_app0.bin"),
    ]
    for pat in pats:
        hits = sorted(glob.glob(pat, recursive=True))
        if hits:
            return hits[0]
    sys.exit("merge_image: boot_app0.bin not found under %s/packages" % home)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default=os.path.join(".pio", "build", "heltec_v3"))
    ap.add_argument("--out", default="dist")
    a = ap.parse_args()

    parts = {
        "bootloader": os.path.join(a.build_dir, "bootloader.bin"),
        "partitions": os.path.join(a.build_dir, "partitions.bin"),
        "firmware": os.path.join(a.build_dir, "firmware.bin"),
    }
    for name, path in parts.items():
        if not os.path.isfile(path):
            sys.exit("merge_image: missing %s at %s (run pio run -e heltec_v3 first)" % (name, path))
    boot_app0 = find_boot_app0()

    os.makedirs(a.out, exist_ok=True)
    factory = os.path.join(a.out, "xrp-ticker-factory.bin")
    cmd = [
        sys.executable, "-m", "esptool", "--chip", "esp32s3", "merge-bin",
        "--flash-mode", "dio", "--flash-size", "8MB", "-o", factory,
        hex(BOOTLOADER), parts["bootloader"],
        hex(PARTITIONS), parts["partitions"],
        hex(BOOT_APP0), boot_app0,
        hex(APP), parts["firmware"],
    ]
    print(" ".join(cmd))
    subprocess.check_call(cmd)
    shutil.copyfile(parts["firmware"], os.path.join(a.out, "xrp-ticker-app.bin"))
    shutil.copyfile(boot_app0, os.path.join(a.out, "boot_app0.bin"))  # for the keep-settings update
    for f in ("xrp-ticker-factory.bin", "xrp-ticker-app.bin"):
        p = os.path.join(a.out, f)
        print("%s %d bytes" % (p, os.path.getsize(p)))


if __name__ == "__main__":
    main()
