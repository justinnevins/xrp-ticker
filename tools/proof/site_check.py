#!/usr/bin/env python3
"""Check the website, the browser installer and the settings app without a board.

- Every local link and script in site/*.html points to a file that exists.
- Every script (site/*.js, inline scripts, web/index.html) parses.
- Every manifest the installer asks for is one release.yml builds and publishes.

Needs node. Usage: python tools/proof/site_check.py [root]
"""
import glob
import os
import re
import subprocess
import sys
import tempfile


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def syntax_error(code, module):
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "s.mjs" if module else "s.js")
        with open(p, "w", encoding="utf-8") as f:
            f.write(code)
        r = subprocess.run(["node", "--check", p], capture_output=True, text=True)
    if r.returncode == 0:
        return None
    return next((l for l in r.stderr.split("\n") if "Error" in l), "does not parse")


def check(root="."):
    errors = []
    pages = sorted(glob.glob(os.path.join(root, "site", "*.html"))) + [os.path.join(root, "web", "index.html")]
    for page in pages:
        text, name = read(page), os.path.relpath(page, root)
        for attrs, code in re.findall(r"<script\b([^>]*)>(.*?)</script>", text, re.S | re.I):
            if code.strip() and "json" not in attrs:
                err = syntax_error(code, "module" in attrs)
                if err:
                    errors.append("%s: script %s" % (name, err))
        if not name.startswith("site"):
            continue  # the settings app's links are served by the board
        markup = re.sub(r"<script\b[^>]*>.*?</script>", lambda m: m.group(0).split(">")[0] + ">", text, flags=re.S | re.I)
        for ref in re.findall(r'\b(?:href|src)="([^"]+)"', markup):
            if re.match(r"^([a-z]+:|//|#)", ref):
                continue
            target = ref.split("#")[0].split("?")[0]
            if target and not os.path.isfile(os.path.join(os.path.dirname(page), target)):
                errors.append("%s: missing %s" % (name, ref))
    for js in sorted(glob.glob(os.path.join(root, "site", "*.js"))):
        err = syntax_error(read(js), False)
        if err:
            errors.append("%s: %s" % (os.path.relpath(js, root), err))
    release = read(os.path.join(root, ".github", "workflows", "release.yml"))
    published = re.search(r"cp (dist/.*) _site/firmware/", release)
    published = {os.path.basename(p) for p in published.group(1).split()} if published else set()
    wanted = set(re.findall(r"firmware/([\w.-]+\.json)", read(os.path.join(root, "site", "install.html"))))
    for m in sorted(wanted - published):
        errors.append("site/install.html asks for firmware/%s, which release.yml does not publish" % m)
    return errors


if __name__ == "__main__":
    found = check(sys.argv[1] if len(sys.argv) > 1 else ".")
    for e in found:
        print("FAIL " + e)
    print("Site check: %s" % ("%d problem(s)" % len(found) if found else "pass"))
    sys.exit(1 if found else 0)
