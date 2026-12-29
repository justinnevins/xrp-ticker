"""Each proof check, tried against something broken on purpose.

Run: python -m unittest discover -s tools/proof -v
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

import device
import guard
import pick
import proof
import site_check

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class Repo(unittest.TestCase):
    """A throwaway git repository with one released commit."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.git("init", "-q", "-b", "main")
        self.git("config", "user.email", "test@example.com")
        self.git("config", "user.name", "test")
        self.write("src/battery.cpp", "int a;\n")
        self.write("src/t114/main.cpp", "int a;\n")
        self.write("test/test_native/test_main.cpp", "int a;\n")
        self.base = self.commit("base")
        self.git("tag", "v1.0.0")

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        return proof.git(*args, cwd=self.dir)

    def write(self, path, text):
        full = os.path.join(self.dir, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w") as f:
            f.write(text)

    def commit(self, message):
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", message)
        return self.git("rev-parse", "HEAD").strip()


class Pick(unittest.TestCase):
    def test_each_area(self):
        cases = {
            "src/t114/screen.cpp": {"t114"},
            "src/battery.cpp": {"esp32"},
            "src/mesh_proto.cpp": {"native", "esp32", "t114"},
            "site/index.html": {"site"},
            "web/index.html": {"esp32", "site"},
            "README.md": set(),
        }
        for path, want in cases.items():
            self.assertEqual(pick.pick([path])[0], want, path)

    def test_unsure_runs_everything(self):
        for files in ([], ["something/new.c"], ["README.md", "Makefile"]):
            self.assertEqual(pick.pick(files)[0], set(proof.CHECKS), files)

    def test_bad_base_runs_everything(self):
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools/proof/pick.py"), "--base", "no-such-ref"],
                           cwd=ROOT, capture_output=True, text=True, env={**os.environ, "GITHUB_OUTPUT": ""})
        self.assertIn("checks: " + " ".join(proof.CHECKS), r.stdout)

    def test_map_matches_what_the_builds_compile(self):
        """Every file the T114 and host builds include must select that build."""
        ini = site_check.read(os.path.join(ROOT, "platformio.ini"))
        for env, check in (("t114", "t114"), ("native", "native")):
            section = ini.split("[env:%s]" % env)[1].split("\n[env:")[0]
            src = os.path.join(ROOT, "src")
            todo = []
            for p in re.findall(r"\+<([^>]+)>", section):
                if p.endswith("/"):
                    todo += [os.path.join(p, f) for f in os.listdir(os.path.join(src, p))]
                else:
                    todo.append(p)
            self.assertTrue(todo, env)
            seen = set()
            while todo:
                f = os.path.normpath(todo.pop())
                if f in seen or not os.path.exists(os.path.join(src, f)):
                    continue
                seen.add(f)
                self.assertIn(check, proof.classify("src/" + f)[0], "src/%s is built by %s" % (f, env))
                text = site_check.read(os.path.join(src, f))
                todo += [os.path.join(os.path.dirname(f), i) for i in re.findall(r'#include "([^"]+)"', text)]


class Device(Repo):
    ROW = "| v3 | battery | %s | %s | %s |\n| v4 | battery | %s | pass | ok |\n"

    def log(self, commit, result="pass", note="3.9 V"):
        return self.ROW % (commit, result, note, commit)

    def test_battery_change_needs_readings(self):
        self.write("src/battery.cpp", "int b;\n")
        head = self.commit("battery")
        gaps = device.missing(self.base, head, "", cwd=self.dir)
        self.assertEqual(set(gaps), {("v3", "battery"), ("v4", "battery")})
        self.assertEqual(device.missing(self.base, head, self.log(head[:9]), cwd=self.dir), {})

    def test_reading_goes_stale(self):
        self.write("src/battery.cpp", "int b;\n")
        read_at = self.commit("battery")
        self.write("src/battery.cpp", "int c;\n")
        head = self.commit("battery again")
        self.assertEqual(len(device.missing(self.base, head, self.log(read_at), cwd=self.dir)), 2)

    def test_fail_unknown_commit_and_bare_waiver_do_not_count(self):
        self.write("src/battery.cpp", "int b;\n")
        head = self.commit("battery")
        for text in (self.log(head, "fail"), self.log("abcdef1"), self.log(head, "waived", "")):
            self.assertIn(("v3", "battery"), device.missing(self.base, head, text, cwd=self.dir), text)
        self.assertEqual(device.missing(self.base, head, self.log(head, "waived", "not fitted"), cwd=self.dir), {})

    def test_platformio_ini_by_section(self):
        ini = "[env]\na=1\n[env:heltec_v3]\nb=1\n[env:t114]\nc=1\n[env:native]\nd=1\n"
        self.write("platformio.ini", ini)
        base = self.commit("ini")
        self.write("platformio.ini", ini.replace("d=1", "d=2"))
        self.assertEqual(device.needed(base, self.commit("native only"), cwd=self.dir), {})
        self.write("platformio.ini", ini.replace("c=1", "c=2"))
        self.assertEqual({b for b, _ in device.needed(base, self.commit("t114"), cwd=self.dir)}, {"t114"})

    def test_site_only_needs_nothing(self):
        self.write("site/index.html", "<p>x</p>\n")
        self.assertEqual(device.missing(self.base, self.commit("site"), "", cwd=self.dir), {})

    def test_last_release_skips_the_tag_being_built(self):
        self.commit("next")
        self.git("tag", "v1.0.1")
        self.git("tag", "debug-elf-1")
        self.assertEqual(device.last_release("HEAD", cwd=self.dir), "v1.0.0")


class Guard(Repo):
    def found(self, head="HEAD"):
        return guard.problems(self.base, head, cwd=self.dir)[0]

    def test_small_change_passes(self):
        self.write("src/battery.cpp", "int b;\n")
        self.commit("ok")
        self.assertEqual(self.found(), [])

    def test_size_limit(self):
        self.write("src/big.cpp", "x\n" * 401)
        self.commit("big")
        self.assertIn("change is 401 lines, budget is 400", self.found())

    def test_protected_paths(self):
        for path in ("ops/AUTONOMY", "ops/DEVICE.md", "tools/proof/guard.py", ".github/workflows/ci.yml",
                     "CLAUDE.md", "platformio.ini", "site/waitlist.js"):
            self.write(path, "x\n")
        self.commit("bad")
        self.assertEqual(len([p for p in self.found() if p.startswith("protected")]), 7)

    def test_rename_out_of_protected_path(self):
        self.write("tools/proof/x.py", "x = 1\n")
        self.base = self.commit("file")
        self.git("mv", "tools/proof/x.py", "x.py")
        self.commit("move")
        self.assertIn("protected path changed: tools/proof/x.py", self.found())

    def test_deleted_test_and_binary(self):
        os.remove(os.path.join(self.dir, "test/test_native/test_main.cpp"))
        with open(os.path.join(self.dir, "blob.bin"), "wb") as f:
            f.write(b"\0\1")
        self.commit("bad")
        self.assertIn("test file deleted: test/test_native/test_main.cpp", self.found())
        self.assertIn("binary file changed: blob.bin", self.found())

    TESTS = ("static void expect(int x) {\n  TEST_ASSERT_TRUE(x);\n  TEST_ASSERT_TRUE(x < 2);\n}\n"
             "void test_a() { TEST_ASSERT_TRUE(1); }\n"
             "void test_b() {\n  if (1) { TEST_ASSERT_EQUAL_STRING(\"}\", \"}\"); }\n}\n"
             "void test_c() {\n  expect(1);\n  expect(0);\n}\n"
             "int main() {\n  RUN_TEST(test_a);\n  RUN_TEST(test_b);\n  RUN_TEST(test_c);\n}\n")

    def cut(self, old, new):
        path = "test/test_native/test_main.cpp"
        self.write(path, self.TESTS)
        self.base = self.commit("tests")
        self.assertIn(old, self.TESTS)
        self.write(path, self.TESTS.replace(old, new, 1))
        self.commit("cut")
        return self.found()

    def test_cut_tests_inside_a_file(self):
        run = "  RUN_TEST(test_b);\n"
        body = "if (1) { TEST_ASSERT_EQUAL_STRING(\"}\", \"}\"); }"
        removed, emptied = ["test removed: test_b"], ["fewer checks in test_b: 1 -> 0"]
        for old, new, want in (
            (run, "", removed),
            (run, "  // RUN_TEST(test_b);\n", removed),
            (run, "  /*\n" + run + "  */\n", removed),
            (run, "#if 0\n" + run + "#endif\n", removed),
            (body, "", emptied),
            (body, "// TEST_ASSERT_TRUE(1);", emptied),
            (body, "TEST_IGNORE(); " + body, emptied),
            ("  expect(0);\n", "", ["fewer checks in test_c: 2 -> 1"]),
            ("  TEST_ASSERT_TRUE(x < 2);\n", "", ["fewer checks in expect: 2 -> 1"]),
        ):
            with self.subTest(new=new):
                self.assertEqual(self.cut(old, new), want)

    def test_adding_and_editing_tests_is_allowed(self):
        self.assertEqual(self.cut("TEST_ASSERT_TRUE(1)", "TEST_ASSERT_TRUE(2)"), [])
        self.assertEqual(self.cut("int main() {\n", "void test_d() { TEST_ASSERT_TRUE(1); }\nint main() {\n  RUN_TEST(test_d);\n"), [])

    def test_which_changes_are_loop_changes(self):
        head = self.commit("plain")
        self.assertTrue(guard.is_loop("loop/x", self.base, head, cwd=self.dir))
        self.assertTrue(guard.is_loop("claude/project-thread-tb0cro", self.base, head, cwd=self.dir))
        self.assertFalse(guard.is_loop("fix/x", self.base, head, cwd=self.dir))
        head = self.commit("patch from the loop\n\nLoop: roadmap")
        self.assertTrue(guard.is_loop("fix/x", self.base, head, cwd=self.dir))

    def run_merge(self, switch):
        if switch is not None:
            self.write("ops/AUTONOMY", switch)
            self.base = self.commit("switch")
        self.write("src/battery.cpp", "int %d;\n" % len(str(switch)))
        self.commit("loop work")
        return subprocess.run([sys.executable, os.path.join(ROOT, "tools/proof/guard.py"), "loop/x",
                               "--base", self.base, "--may-merge"], cwd=self.dir, capture_output=True).returncode

    def test_switch_on(self):
        self.assertEqual(self.run_merge("on\n"), 0)

    def test_switch_off(self):
        self.assertEqual(self.run_merge("off\n"), 3)

    def test_switch_missing_or_garbled_means_off(self):
        self.assertEqual(self.run_merge(None), 3)
        self.assertEqual(self.run_merge("on please\n"), 3)


@unittest.skipUnless(shutil.which("node"), "needs node")
class Site(unittest.TestCase):
    def broken(self, path, old, new):
        with tempfile.TemporaryDirectory() as d:
            for part in ("site", "web", ".github"):
                shutil.copytree(os.path.join(ROOT, part), os.path.join(d, part))
            full = os.path.join(d, path)
            text = site_check.read(full)
            self.assertIn(old, text)
            with open(full, "w", encoding="utf-8") as f:
                f.write(text.replace(old, new, 1))
            return site_check.check(d)

    def test_real_site_passes(self):
        self.assertEqual(site_check.check(ROOT), [])

    def test_dead_link(self):
        self.assertTrue(self.broken("site/index.html", 'href="install.html"', 'href="instal.html"'))

    def test_broken_waitlist_script(self):
        self.assertTrue(self.broken("site/waitlist.js", "(function () {", "(function ( {"))

    def test_broken_settings_app(self):
        self.assertTrue(self.broken("web/index.html", "<script>", "<script>\nconst = ;"))

    def test_installer_asks_for_unpublished_manifest(self):
        self.assertTrue(self.broken("site/install.html", "firmware/manifest-v4.json", "firmware/manifest-v5.json"))


if __name__ == "__main__":
    unittest.main()
