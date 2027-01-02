#!/usr/bin/env python3
"""image/run can choose or disable its QEMU SSH host forwarding port."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
RUN = TOP / "image/run"

QEMU_STUB = """#!{python}
import json, os, sys
with open(os.environ["RUN_LOG"], "a") as f:
    f.write(json.dumps(sys.argv[1:]) + "\\n")
"""


class ImageRunSshPort(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-image-run-ssh.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        (self.build / "images").mkdir(parents=True)
        (self.build / "images/live.iso").write_text("iso")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        stub = self.bin / "qemu-system-x86_64"
        stub.write_text(QEMU_STUB.format(python=sys.executable))
        stub.chmod(0o755)
        self.log = self.root / "qemu.log"

    def invoke(self, *args, ssh_port=None, status=0):
        env = os.environ.copy()
        env.pop("ANDESITE_SSH_PORT", None)
        if ssh_port is not None:
            env["ANDESITE_SSH_PORT"] = ssh_port
        env.update(ANDESITE_BUILD=str(self.build), ANDESITE_NO_KVM="1",
                   PATH=str(self.bin) + os.pathsep + env["PATH"], RUN_LOG=str(self.log))
        self.log.unlink(missing_ok=True)
        result = subprocess.run([str(RUN), *map(str, args)], env=env,
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        runs = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return result, runs

    @staticmethod
    def nic(args):
        return args[args.index("-nic") + 1]

    def test_default_port_and_overrides(self):
        _, runs = self.invoke()
        self.assertEqual(len(runs), 1)
        self.assertEqual(self.nic(runs[0]), "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:2222-:22")

        _, runs = self.invoke("-p", "2230")
        self.assertEqual(self.nic(runs[0]), "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:2230-:22")

        _, runs = self.invoke(ssh_port="2225")
        self.assertEqual(self.nic(runs[0]), "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:2225-:22")

        _, runs = self.invoke("-p", "2230", ssh_port="2225")
        self.assertEqual(self.nic(runs[0]), "user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:2230-:22")

    def test_disable_forward(self):
        for args, port in ((("-p", "0"), None), ((), "none"), ((), "0")):
            with self.subTest(args=args, port=port):
                _, runs = self.invoke(*args, ssh_port=port)
                self.assertEqual(self.nic(runs[0]), "user,model=virtio-net-pci")
                self.assertNotIn("hostfwd", " ".join(runs[0]))

    def test_invalid_ports_fail_before_qemu(self):
        for args, port in ((("-p", "65536"), None), (("-p", "abc"), None), (("-p", "-1"), None),
                           (("-p", ""), None), ((), "65536"), ((), "bad"), ((), "")):
            with self.subTest(args=args, port=port):
                result, runs = self.invoke(*args, ssh_port=port, status=2)
                self.assertIn("SSH port", result.stderr)
                self.assertEqual(runs, [])

    def test_help_lists_port_option(self):
        result, runs = self.invoke("-h")
        self.assertIn("-p", result.stdout)
        self.assertIn("SSH", result.stdout)
        self.assertEqual(runs, [])


if __name__ == "__main__":
    unittest.main()
