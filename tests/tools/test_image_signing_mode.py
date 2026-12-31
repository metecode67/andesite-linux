#!/usr/bin/env python3
"""Exercise the image workflow's signing modes with placeholders, not real keys."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[2] / ".github/scripts/images.sh"


class ImageSigningMode(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "keys").mkdir()
        (self.root / "keys/andesite.pub").touch()
        (self.root / "distro.conf").write_text("DISTRO_VERSION=fixture\n")
        self.stub("bin/sudo", 'exec "$@"')
        self.stub(".github/scripts/check-key.sh",
                  'echo verify >> events; test "$SIGNING_KEY" = fixture-valid')
        self.stub("build/host/bin/quarry", '''
test "$1" = keygen
test -z "${SIGNING_KEY:-}"
echo keygen >> events
touch "$2" "$3"''')
        self.stub("tools/buildall", 'echo "rebuild $*" >> events')
        self.stub("bin/make", '''
test -f keys/andesite.sec
test -f keys/andesite.pub
echo "make $*" >> events''')
        self.stub("image/build", 'echo "image $2" >> events')

    def stub(self, name, body):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
        path.chmod(0o755)

    def build(self, publish, key):
        env = {"PATH": str(self.root / "bin") + os.pathsep + os.defpath,
               "PUBLISH": publish, "SIGNING_KEY": key}
        p = subprocess.run(["bash", str(SCRIPT)], cwd=self.root, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertFalse((self.root / "keys/andesite.sec").exists(), "key not cleaned up")
        events = self.root / "events"
        return p.returncode, events.read_text().splitlines() if events.exists() else []

    def test_trial_ignores_configured_key(self):
        self.assertEqual(self.build("false", "fixture-valid"), (0, [
            "keygen", "rebuild -p 1", "make repo", "image standard", "image desktop"]))

    def test_trial_without_key(self):
        self.assertEqual(self.build("false", ""), (0, [
            "keygen", "rebuild -p 1", "make repo", "image standard", "image desktop"]))

    def test_publish_verifies_key(self):
        self.assertEqual(self.build("true", "fixture-valid"), (0, [
            "verify", "make repo", "image standard", "image desktop"]))

    def test_publish_rejects_missing_key(self):
        self.assertEqual(self.build("true", ""), (1, []))

    def test_publish_stops_when_verification_fails(self):
        self.assertEqual(self.build("true", "fixture-invalid"), (1, ["verify"]))


if __name__ == "__main__":
    unittest.main()
