#!/usr/bin/env python3
"""Read the changed files and pick the checks.

Usage: python tools/proof/pick.py [--base origin/main] [--head HEAD] [--all]

Runs everything when unsure: unknown file, no changes found, or git cannot compare.
In GitHub Actions it also writes checks=... to GITHUB_OUTPUT.
"""
import argparse
import os
import subprocess

import device
import proof


def pick(files):
    """(checks, reasons). reasons is a list of lines for the log."""
    if not files:
        return set(proof.CHECKS), ["no changed files found: running everything"]
    checks, reasons = set(), []
    for f in files:
        c, _, known = proof.classify(f)
        checks |= c
        reasons.append("%s -> %s" % (f, ", ".join(sorted(c)) or "nothing") + ("" if known else " (unknown file)"))
    return checks, reasons


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default="origin/main")
    ap.add_argument("--head", default="HEAD")
    ap.add_argument("--all", action="store_true")
    a = ap.parse_args()
    readings = set()
    if a.all:
        checks, reasons = set(proof.CHECKS), ["asked for everything"]
    else:
        try:
            files = proof.changed_files(a.base, a.head)
            checks, reasons = pick(files)
            readings = set(device.needed(a.base, a.head))
        except subprocess.CalledProcessError as e:
            checks, reasons = set(proof.CHECKS), ["cannot compare with %s: running everything (%s)" % (a.base, e.stderr.strip())]
    for r in reasons:
        print(r)
    ordered = [c for c in proof.CHECKS if c in checks]
    print("checks: " + (" ".join(ordered) or "none"))
    if readings:
        print("real-board readings before the next release: " + ", ".join("%s %s" % r for r in sorted(readings)))
    out = os.environ.get("GITHUB_OUTPUT")
    if out:
        with open(out, "a") as f:
            f.write("checks=%s\n" % " ".join(ordered))


if __name__ == "__main__":
    main()
