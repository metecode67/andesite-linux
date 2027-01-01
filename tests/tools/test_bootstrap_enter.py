#!/usr/bin/env python3
"""Exercise the mount setup of bootstrap/enter without namespaces or root."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]


class BootstrapEnter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-enter.")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        self.root = self.top / "root"
        (self.root / "usr/bin").mkdir(parents=True)
        self.bin = self.top / "bin"
        self.bin.mkdir()
        self.mounts_log = self.top / "mounts"
        self.stub("unshare", """
while [ "$#" -gt 0 ]; do
    case "$1" in
        --mount|--pid|--fork) shift ;;
        --propagation) shift 2 ;;
        *) break ;;
    esac
done
exec "$@"
""")
        self.stub("mount", """
{ printf '%s\\t' "$@"; printf '\\n'; } >> "$MOUNT_LOG"
""")
        self.stub("chroot", "exit 0\n")

    def stub(self, name, body):
        path = self.bin / name
        path.write_text("#!/bin/sh\nset -eu\n" + body.lstrip())
        path.chmod(0o755)

    def enter(self):
        env = dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
                   MOUNT_LOG=str(self.mounts_log))
        p = subprocess.run([str(TOP / "bootstrap/enter"), "--root", str(self.root), "/bin/true"],
                           env=env, capture_output=True, text=True, timeout=15)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        return [line.rstrip("\t").split("\t") for line in self.mounts_log.read_text().splitlines()]

    def mounted(self, mounts, kind, target):
        return [m for m in mounts if "-t" in m and m[m.index("-t") + 1] == kind
                and m[-1] == str(target)]

    def test_private_sysfs_and_tmpfs(self):
        mounts = self.enter()
        self.assertTrue(self.mounted(mounts, "sysfs", self.root / "sys"),
                        "no fresh sysfs on root/sys")
        self.assertTrue((self.root / "sys").is_dir())
        self.assertIn("ro,nosuid,nodev,noexec", self.mounted(mounts, "sysfs", self.root / "sys")[0])
        tmp = self.mounted(mounts, "tmpfs", self.root / "tmp")
        self.assertTrue(tmp, "no private tmpfs on root/tmp")
        self.assertTrue(any("mode=1777" in " ".join(m) for m in tmp), tmp)
        self.assertTrue((self.root / "tmp").is_dir())


if __name__ == "__main__":
    unittest.main()
