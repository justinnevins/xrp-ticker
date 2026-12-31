import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))
import sign_release  # noqa: E402


def keypair():
    private = subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout"],
                             check=True, capture_output=True, text=True).stdout
    public = subprocess.run(["openssl", "ec", "-pubout"], input=private,
                            check=True, capture_output=True, text=True).stdout
    return private, public


@unittest.skipUnless(shutil.which("openssl"), "needs openssl")
class SignRelease(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        for name in sign_release.IMAGES.values():
            with open(os.path.join(self.tmp.name, name), "wb") as f:
                f.write(name.encode() * 100)

    def test_version_file_lists_both_boards(self):
        private, public = keypair()
        sign_release.write_version_file("2.10.0", self.tmp.name, private, public)
        with open(os.path.join(self.tmp.name, "update.json")) as f:
            d = json.load(f)
        self.assertEqual(d["version"], "2.10.0")
        self.assertEqual(sorted(d["boards"]), ["v3", "v4"])
        self.assertTrue(base64.b64decode(d["boards"]["v4"]["sig"]))

    def test_wrong_key_is_refused(self):
        with self.assertRaises(SystemExit):
            sign_release.write_version_file("2.10.0", self.tmp.name, keypair()[0], keypair()[1])


if __name__ == "__main__":
    unittest.main()
