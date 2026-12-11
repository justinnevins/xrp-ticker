# Pre-build script.
# 1. FW_VERSION comes from env XRPT_FW_VERSION, else `git describe --tags --always`
#    with a leading "v" stripped.
# 2. Before firmware.bin is made, patch the ELF's esp_app_desc_t so that
#    project_name is "xrp-ticker" and version is FW_VERSION. The Arduino core is
#    precompiled, so its descriptor would otherwise say "arduino-lib-builder".
#    The OTA check in src/web.cpp relies on project_name.
import os
import struct
import subprocess

Import("env")  # noqa: F821  (provided by SCons)

PROJECT_NAME = "xrp-ticker"
APP_DESC_MAGIC = struct.pack("<I", 0xABCD5432)


def fw_version():
    v = os.environ.get("XRPT_FW_VERSION", "").strip()
    if not v:
        try:
            v = subprocess.check_output(
                ["git", "describe", "--tags", "--always"],
                cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
                stderr=subprocess.DEVNULL,
            ).decode().strip()
        except Exception:
            v = "0.0.0-dev"
    if v.startswith("v"):
        v = v[1:]
    return v[:31]


FW_VERSION = fw_version()
print("XRPT version.py: FW_VERSION=%s" % FW_VERSION)
env.Append(CPPDEFINES=[("FW_VERSION", '\\"%s\\"' % FW_VERSION)])  # noqa: F821


def patch_app_desc(source, target, env):
    elf = env.subst("$BUILD_DIR/${PROGNAME}.elf")
    with open(elf, "r+b") as f:
        data = f.read()
        idx = data.find(APP_DESC_MAGIC)
        if idx < 0:
            raise SystemExit("version.py: esp_app_desc_t magic not found in ELF")
        if data.find(APP_DESC_MAGIC, idx + 4) >= 0:
            raise SystemExit("version.py: esp_app_desc_t magic found twice in ELF")
        # esp_app_desc_t: magic(4) secure_version(4) reserv1(8) version[32] project_name[32]
        f.seek(idx + 16)
        f.write(FW_VERSION.encode().ljust(32, b"\0")[:32])
        f.seek(idx + 48)
        f.write(PROJECT_NAME.encode().ljust(32, b"\0")[:32])
    print("XRPT version.py: app descriptor set to %s %s" % (PROJECT_NAME, FW_VERSION))


env.AddPreAction("$BUILD_DIR/${PROGNAME}.bin", patch_app_desc)  # noqa: F821
