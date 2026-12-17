# Pre-build script for the T114 display firmware.
# 1. FW_VERSION as in version.py (env XRPT_FW_VERSION, else git describe).
# 2. After firmware.hex is linked, write firmware.uf2 next to it (drag-and-drop install
#    on the T114's UF2 bootloader drive), using uf2conv.py from the Adafruit nRF52 core.
import os
import subprocess
import sys

Import("env")  # noqa: F821

UF2_FAMILY = "0xADA52840"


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
print("XRPT t114.py: FW_VERSION=%s" % FW_VERSION)
env.Append(CPPDEFINES=[("FW_VERSION", '\\"%s\\"' % FW_VERSION)])  # noqa: F821


def make_uf2(source, target, env):
    fw = env.PioPlatform().get_package_dir("framework-arduinoadafruitnrf52")
    tool = os.path.join(fw, "tools", "uf2conv", "uf2conv.py")
    hexf = env.subst("$BUILD_DIR/${PROGNAME}.hex")
    out = env.subst("$BUILD_DIR/${PROGNAME}.uf2")
    subprocess.check_call([sys.executable, tool, hexf, "-c", "-f", UF2_FAMILY, "-o", out])
    print("XRPT t114.py: wrote %s" % out)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", make_uf2)  # noqa: F821
