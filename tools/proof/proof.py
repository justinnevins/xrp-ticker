"""Which parts of the project a changed file affects. Used by pick.py, device.py and guard.py.

Anything not listed here is "unsure": every check runs and every reading is needed.
"""
import fnmatch
import re
import subprocess

# Checks CI can run.
CHECKS = ("native", "esp32", "t114", "site", "proof")

# Board readings only a person with the real board can take (see CLAUDE.md).
ESP = ("v3", "v4")
ALL_READINGS = [(b, r) for b in ESP for r in ("boot", "screen", "battery", "radio", "update")]
ALL_READINGS += [("t114", r) for r in ("screen", "battery", "radio")]


def both(*readings):
    return [(b, r) for b in ESP for r in readings]


T114 = [("t114", "screen"), ("t114", "battery"), ("t114", "radio")]

# First match wins: (pattern, checks, readings). "*" also matches "/".
RULES = [
    # Never reaches a board or the site.
    ("*.md", (), []),
    ("docs/*", (), []),
    ("LICENSE", (), []),
    ("tools/lab/*", (), []),
    ("platformio.ini", CHECKS, []),  # readings depend on the section: see ini_readings()
    (".gitignore", (), []),
    ("ops/*", ("proof",), []),
    # The checks themselves.
    ("tools/proof/*", CHECKS, []),
    (".github/workflows/release.yml", CHECKS, []),  # tool pins: see release_pins_changed()
    (".github/*", CHECKS, []),
    # T114 only.
    ("src/t114/*", ("t114",), T114),
    ("variants/t114/*", ("t114",), T114),
    ("boards/xrpt_t114.json", ("t114",), T114),
    ("scripts/t114.py", ("t114",), T114),
    # Mesh protocol: compiled into all three boards and the host tests.
    ("src/mesh_proto.*", ("native", "esp32", "t114"), both("radio") + [("t114", "radio")]),
    ("src/aes_lite.*", ("native", "esp32", "t114"), both("radio") + [("t114", "radio")]),
    ("src/ticker_frame.*", ("native", "esp32", "t114"), both("radio") + [("t114", "radio")]),
    # V3 and V4 firmware that the host tests also compile.
    ("src/currency.*", ("native", "esp32"), both("boot", "screen")),
    ("src/price_engine.*", ("native", "esp32"), both("boot", "screen")),
    ("src/config_schema.*", ("native", "esp32"), both("boot")),
    ("src/payment.*", ("native", "esp32"), both("boot")),
    ("src/feed.*", ("native", "esp32"), both("radio")),
    # V3 and V4 only.
    ("src/battery.*", ("esp32",), both("battery")),
    ("src/board.h", ("esp32",), both("boot", "screen", "battery", "radio")),
    ("src/mesh.*", ("esp32",), both("radio")),
    ("src/display_ui.*", ("esp32",), both("screen")),
    ("src/xrp_logo.h", ("esp32",), both("screen")),
    ("src/web.*", ("esp32",), both("boot", "update")),
    ("src/update_info.*", ("native", "esp32"), both("boot", "update")),
    ("src/updater.*", ("esp32",), both("boot", "update")),
    ("src/update_key.h", ("esp32",), both("update")),
    ("src/*", ("esp32",), both("boot")),
    ("web/*", ("esp32", "site"), []),
    ("scripts/version.py", ("esp32",), both("update")),
    ("scripts/embed_web.py", ("esp32",), both("boot")),
    ("scripts/merge_image.py", ("esp32", "site"), both("boot", "update")),
    ("scripts/make_manifest.py", ("site",), []),
    ("scripts/sign_release.py", ("proof",), both("update")),
    # Installer and website.
    ("site/*", ("site",), []),
    ("test/*", ("native",), []),
]


def classify(path):
    """(checks, readings, known) for one changed file."""
    for pattern, checks, readings in RULES:
        if fnmatch.fnmatchcase(path, pattern):
            return set(checks), set(readings), True
    return set(CHECKS), set(ALL_READINGS), False


def git(*args, cwd=None):
    return subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True, text=True).stdout


def changed_files(base, head="HEAD", cwd=None):
    """Files that differ between the merge base of base and head, and head. Renames show both names."""
    out = git("diff", "--name-only", "--no-renames", "%s...%s" % (base, head), cwd=cwd)
    return [f for f in out.split("\n") if f]


def release_pins_changed(base, head="HEAD", cwd=None):
    """True when release.yml changes a tool version, which changes the released firmware."""
    diff = git("diff", "%s...%s" % (base, head), "--", ".github/workflows/release.yml", cwd=cwd)
    return any(re.match(r"^[+-]\s+\w+_VERSION:", line) for line in diff.split("\n"))


def _ini_sections(text):
    out, name = {}, ""
    for line in text.split("\n"):
        line = line.strip()
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
        elif line and not line.startswith(";"):
            out.setdefault(name, []).append(line)
    return out


def ini_readings(base, head="HEAD", cwd=None):
    """Readings for a platformio.ini change, by the sections that differ."""
    def at(ref):
        try:
            return _ini_sections(git("show", "%s:platformio.ini" % ref, cwd=cwd))
        except subprocess.CalledProcessError:
            return {}
    old, new = at(base), at(head)
    changed = {n for n in set(old) | set(new) if old.get(n) != new.get(n)}
    out = set()
    for name in changed:
        if name in ("env:native", "platformio"):
            continue  # host tests and tool defaults
        if name == "env:t114":
            out |= set(T114)
        elif name == "env:heltec_v4":
            out |= {r for r in ALL_READINGS if r[0] == "v4"}
        elif name == "env:heltec_v3":
            out |= {r for r in ALL_READINGS if r[0] in ESP}  # the V4 build extends it
        else:
            out |= set(ALL_READINGS)
    return out
