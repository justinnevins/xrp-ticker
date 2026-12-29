#!/usr/bin/env python3
"""Limits on unattended loop changes, and the loop's off switch.

A loop change is a branch named loop/*, the roadmap loop's own branch, or any commit with the
line "Loop: roadmap". It may not touch protected paths, delete tests, add binary files or go
over the line budget. Under test/ it may not stop running a test or take checks out of one, even if the
file stays. Other changes are not checked.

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


def code_only(text):
    """C++ source without comments, string contents or #if 0 blocks, which hide or fake tests."""
    text = re.sub(
        r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'""",
        lambda m: '""' if m.group(0)[0] in "\"'" else " ", text, flags=re.S)
    out, off = [], 0  # off: depth of preprocessor blocks inside a disabled one
    for line in text.split("\n"):
        if off:
            if re.match(r"\s*#\s*if", line):
                off += 1
            elif re.match(r"\s*#\s*endif", line):
                off -= 1
            elif off == 1 and re.match(r"\s*#\s*(else|elif)", line):
                off = 0
        elif re.match(r"\s*#\s*if\s+(0|false)\b", line):
            off = 1
        else:
            out.append(line)
    return "\n".join(out)


def functions(code):
    """{name: body} for every function defined at the start of a line."""
    out = {}
    for m in re.finditer(r"^[A-Za-z_][\w:<>*& \t]*?\b(\w+)[ \t]*\([^;{}]*\)\s*\{", code, re.M):
        depth, end = 0, len(code)
        for i in range(m.end() - 1, len(code)):
            depth += {"{": 1, "}": -1}.get(code[i], 0)
            if depth == 0:
                end = i
                break
        out[m.group(1)] = code[m.end():end]
    return out


def tests_at(ref, cwd=None):
    """(tests, helpers) under test/ and the other functions there, each {name: checks}.

    A test is what RUN_TEST runs. A check is a TEST_ASSERT or TEST_FAIL, or a call to a helper
    that has one.
    """
    bodies, run = {}, []
    for path in proof.git("ls-tree", "-r", "--name-only", ref, "--", "test", cwd=cwd).split("\n"):
        if path.endswith((".c", ".cc", ".cpp", ".h", ".hpp", ".ino")):
            code = code_only(proof.git("show", "%s:%s" % (ref, path), cwd=cwd))
            bodies.update(functions(code))
            run += re.findall(r"\bRUN_TEST\s*\(\s*(\w+)", code)
    check = r"\bTEST_(?:ASSERT|FAIL)\w*"
    helpers = set()
    while True:
        call = "|".join([check] + [r"\b%s(?=\s*\()" % h for h in sorted(helpers)])
        more = {n for n, b in bodies.items() if n not in run and n != "main" and re.search(call, b)}
        if more == helpers:
            break
        helpers = more

    def count(name):
        body = bodies.get(name, "")
        return 0 if "TEST_IGNORE" in body else len(re.findall(call, body))

    return {n: count(n) for n in run}, {n: count(n) for n in bodies if n not in run}


def removed_tests(base, head, cwd=None):
    """Tests no longer run, and tests or their helpers that make fewer checks than at the merge base."""
    old, old_helpers = tests_at(proof.git("merge-base", base, head, cwd=cwd).strip(), cwd=cwd)
    new, new_helpers = tests_at(head, cwd=cwd)
    out = ["test removed: " + n for n in sorted(old) if n not in new]
    for before, after in ((old, new), (old_helpers, new_helpers)):
        out += ["fewer checks in %s: %d -> %d" % (n, before[n], after[n])
                for n in sorted(before) if n in after and after[n] < before[n]]
    return out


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
    out += removed_tests(base, head, cwd=cwd)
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
