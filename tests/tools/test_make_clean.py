"""Check the real cleanup targets without deleting anything."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]


class MakeClean(unittest.TestCase):
    def test_cleanup_operands(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            record = root / "operands"
            rm = root / "rm"
            rm.write_text(
                '#!/bin/sh\n'
                '[ "$1" = -rf ] || exit 2\n'
                'shift\n'
                'case "$1" in --) shift ;; -*) exit 2 ;; esac\n'
                'printf "%s\\n" "$@" > "$RM_RECORD"\n')
            rm.chmod(0o755)
            env = dict(os.environ, PATH=tmp + os.pathsep + os.environ["PATH"],
                       RM_RECORD=str(record))
            env.pop("MAKEFLAGS", None)
            for build in (None, "output tree", "-scratch"):
                if build is None:
                    env.pop("ANDESITE_BUILD", None)
                else:
                    env["ANDESITE_BUILD"] = build
                base = build or "build"
                for target in ("clean", "distclean"):
                    with self.subTest(target=target, build=build):
                        record.unlink(missing_ok=True)
                        r = subprocess.run(["make", "-s", "-f", str(TOP / "Makefile"), target],
                                           cwd=root, env=env, capture_output=True, text=True,
                                           timeout=10)
                        self.assertEqual(r.returncode, 0, r.stderr)
                        expected = ([base] if target == "distclean" else
                                    [base + "/" + sub for sub in ("work", "images", "test", "host")])
                        self.assertEqual(record.read_text().splitlines(), expected)


if __name__ == "__main__":
    unittest.main()
