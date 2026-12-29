#!/usr/bin/env python3
"""The device step: which real-board readings does the next release need, and are they recorded?

Usage: python tools/proof/device.py [--since v2.9.0] [--head HEAD]

Compares head with the last release tag. Exit 1 while a needed reading is missing from
ops/DEVICE.md. A recorded reading counts only if no file that needs it changed after the
commit that was on the board.
"""
import argparse
import os
import re
import subprocess
import sys

import proof

LOG = "ops/DEVICE.md"
TAG = re.compile(r"^v(\d+)\.(\d+)\.(\d+)$")


def last_release(head, cwd=None):
    """Highest vX.Y.Z tag reachable from head, not counting a tag on head itself."""
    here = set(proof.git("tag", "--points-at", head, cwd=cwd).split())
    tags = [t for t in proof.git("tag", "--merged", head, cwd=cwd).split() if TAG.match(t) and t not in here]
    return max(tags, key=lambda t: tuple(map(int, TAG.match(t).groups())), default=None)


def needed(base, head="HEAD", cwd=None):
    """{(board, reading): [files that ask for it]}"""
    out = {}
    for f in proof.changed_files(base, head, cwd=cwd):
        readings = proof.classify(f)[1]
        if f == ".github/workflows/release.yml" and proof.release_pins_changed(base, head, cwd=cwd):
            readings = proof.both("boot", "update") + proof.T114
        if f == "platformio.ini":
            readings = proof.ini_readings(base, head, cwd=cwd)
        for r in readings:
            out.setdefault(r, []).append(f)
    return out


def recorded(text):
    """Rows of the log as (board, reading, commit, result, note)."""
    rows = []
    for line in text.split("\n"):
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if line.startswith("|") and len(cells) == 5 and cells[0] in ("v3", "v4", "t114"):
            rows.append(tuple(cells))
    return rows


def still_good(key, commit, head, cwd=None):
    """True if nothing that needs this reading changed between the commit read and head."""
    if not re.match(r"^[0-9a-f]{7,40}$", commit):
        return False
    try:
        proof.git("merge-base", "--is-ancestor", commit, head, cwd=cwd)
        return key not in needed(commit, head, cwd=cwd)
    except subprocess.CalledProcessError:
        return False  # not a commit in this history


def missing(base, head, text, cwd=None):
    gaps = {}
    for key, files in needed(base, head, cwd=cwd).items():
        ok = any(
            (b, r) == key and (res == "pass" or (res == "waived" and note)) and still_good(key, commit, head, cwd=cwd)
            for b, r, commit, res, note in recorded(text)
        )
        if not ok:
            gaps[key] = files
    return gaps


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--since")
    ap.add_argument("--head", default="HEAD")
    a = ap.parse_args()
    base = a.since or last_release(a.head)
    if not base:
        sys.exit("Device step: no earlier release tag found (fetch tags, or pass --since).")
    text = ""
    if os.path.exists(LOG):
        with open(LOG, encoding="utf-8") as f:
            text = f.read()
    want = needed(base, a.head)
    gaps = missing(base, a.head, text)
    print("Device step: changes since %s need %d real-board reading(s), %d missing." % (base, len(want), len(gaps)))
    for (board, reading), files in sorted(gaps.items()):
        print("- %s %s (changed: %s)" % (board, reading, ", ".join(files[:4]) + (" ..." if len(files) > 4 else "")))
    if gaps:
        sys.exit(1)


if __name__ == "__main__":
    main()
