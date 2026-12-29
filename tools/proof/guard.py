#!/usr/bin/env python3
"""Limits on unattended loop changes, and the loop's off switch.

A loop change is a branch named loop/*, the roadmap loop's own branch, or any commit with the
line "Loop: roadmap". It may not touch protected paths, delete tests, add binary files or go
over the line budget. Other changes are not checked.

Usage: python guard.py <branch> [--base origin/main] [--head HEAD]
       python guard.py <branch> ... --may-merge     (also requires ops/AUTONOMY = on)
Exit 0 = allowed. Exit 1 = refused. With --may-merge, exit 3 = do not merge, nothing wrong.
The idea is from a sibling project's loop guard.
"""
import argparse
import re
import sys

import proof

LOOP_BRANCHES = ("claude/project-thread-tb0cro",)
MAX_LINES = 400  # added + removed; .md files and ops/ do not count
PROTECTED = (
    ".github/", "ops/", "tools/proof/", "tools/lab/", "CLAUDE.md", "LICENSE", ".gitignore",
    "platformio.ini", "boards/", "variants/", "scripts/", "src/certs.h", "site/waitlist.js",
    "docs/v2/",
)


def is_loop(branch, base, head, cwd=None):
    if branch.startswith("loop/") or branch in LOOP_BRANCHES:
        return True
    messages = proof.git("log", "--format=%B", "%s..%s" % (base, head), cwd=cwd)
    return re.search(r"^Loop: roadmap\s*$", messages, re.M | re.I) is not None


def problems(base, head, cwd=None):
    rng = "%s...%s" % (base, head)
    out, lines = [], 0
    for row in proof.git("diff", "--name-status", "--no-renames", rng, cwd=cwd).split("\n"):
        if not row:
            continue
        status, path = row.split("\t", 1)
        if any(path == p or (p.endswith("/") and path.startswith(p)) for p in PROTECTED):
            out.append("protected path changed: " + path)
        if status == "D" and path.startswith("test/"):
            out.append("test file deleted: " + path)
    for row in proof.git("diff", "--numstat", "--no-renames", rng, cwd=cwd).split("\n"):
        if not row:
            continue
        added, removed, path = row.split("\t", 2)
        if added == "-":
            out.append("binary file changed: " + path)
        elif not (path.startswith("ops/") or path.endswith(".md")):
            lines += int(added) + int(removed)
    if lines > MAX_LINES:
        out.append("change is %d lines, budget is %d" % (lines, MAX_LINES))
    return out, lines


def switch_is_on(path="ops/AUTONOMY"):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read().strip() == "on"
    except OSError:
        return False  # no switch file means off


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("branch")
    ap.add_argument("--base", default="origin/main")
    ap.add_argument("--head", default="HEAD")
    ap.add_argument("--may-merge", action="store_true")
    a = ap.parse_args()
    if not is_loop(a.branch, a.base, a.head):
        print('Guard: "%s" is not a loop change. No limits apply.' % a.branch)
        sys.exit(3 if a.may_merge else 0)
    found, lines = problems(a.base, a.head)
    if found:
        print("Guard: FAIL\n- " + "\n- ".join(found))
        sys.exit(1)
    print("Guard: pass (%d of %d lines, no protected paths)." % (lines, MAX_LINES))
    if a.may_merge:
        if not switch_is_on():
            print("ops/AUTONOMY is not 'on'. Not merging.")
            sys.exit(3)
        print("ops/AUTONOMY is on. May merge.")


if __name__ == "__main__":
    main()
