# Pre-build script.
# 1. FW_VERSION comes from env XRPT_FW_VERSION, else `git describe --tags --always`
#    with a leading "v" stripped.
# 2. Before firmware.bin is made, patch the ELF's esp_app_desc_t so that
#    project_name is custom_project_name (default "xrp-ticker") and version is FW_VERSION. The Arduino core is
#    precompiled, so its descriptor would otherwise say "arduino-lib-builder".
#    The OTA check in src/web.cpp relies on project_name.
import os
import struct
import subprocess

Import("env")  # noqa: F821  (provided by SCons)

PROJECT_NAME = env.GetProjectOption("custom_project_name", "xrp-ticker")  # noqa: F821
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
env.Append(CPPDEFINES=[("XRPT_PROJECT_NAME", '\\"%s\\"' % PROJECT_NAME)])  # noqa: F821


def appdesc_offset(data):
    """File offset of the .flash.appdesc section in a 32-bit little-endian ELF."""
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return -1
    e_shoff, = struct.unpack_from("<I", data, 0x20)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    def sh(i):
        return struct.unpack_from("<IIIIIIIIII", data, e_shoff + i * e_shentsize)
    strtab_off = sh(e_shstrndx)[4]
    for i in range(e_shnum):
        h = sh(i)
        end = data.index(b"\0", strtab_off + h[0])
        if data[strtab_off + h[0]:end] == b".flash.appdesc":
            return h[4]
    return -1


def patch_app_desc(source, target, env):
    elf = env.subst("$BUILD_DIR/${PROGNAME}.elf")
    with open(elf, "r+b") as f:
        data = f.read()
        idx = appdesc_offset(data)
        if idx < 0 or data[idx:idx + 4] != APP_DESC_MAGIC:
            raise SystemExit("version.py: esp_app_desc_t not found in .flash.appdesc")
        # esp_app_desc_t: magic(4) secure_version(4) reserv1(8) version[32] project_name[32]
        f.seek(idx + 16)
        f.write(FW_VERSION.encode().ljust(32, b"\0")[:32])
        f.seek(idx + 48)
        f.write(PROJECT_NAME.encode().ljust(32, b"\0")[:32])
    print("XRPT version.py: app descriptor set to %s %s" % (PROJECT_NAME, FW_VERSION))


env.AddPreAction("$BUILD_DIR/${PROGNAME}.bin", patch_app_desc)  # noqa: F821
