"""Boot harness checks that need neither a built distribution nor root."""
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from vm import Failure, VM

HERE = Path(__file__).resolve().parent
RUNNER = HERE / "run"
LAUNCHER = HERE.parents[1] / "image/run"
boot = runpy.run_path(str(RUNNER))


class Harness(unittest.TestCase):
    def test_selection(self):
        def run(*args):
            return subprocess.run([sys.executable, RUNNER, *args], capture_output=True, text=True)
        self.assertEqual(run("--list", "-k", "live_bios").stdout, "live_bios\n")
        for args in (("-k", "typo"), ("-j", "0"), ("--package", "two names")):
            self.assertEqual(run(*args).returncode, 2)
        self.assertIn("no such image", run(HERE / "missing.iso").stderr)

    def test_unreadable_repository(self):
        with patch("subprocess.run", return_value=SimpleNamespace(returncode=1, stderr="bad image")):
            with self.assertRaisesRegex(Failure, "bad image"):
                boot["Context"]("broken.iso", 1234)

    def test_network_package(self):
        ctx = SimpleNamespace(package="bc", port=1234)
        vm = Mock()
        vm.name = "guest"
        vm.run.side_effect = ["base\ntree", "", "BAD SIGNATURE", "does not match",
                              "base\nbc\ntree", "", "", "base\ntree"]
        boot["check_package"](ctx, vm)
        self.assertIn("install bc", vm.run.call_args_list[1].args[0])
        self.assertIn("/badindex", vm.run.call_args_list[2].args[0])
        self.assertIn("/badpackage", vm.run.call_args_list[3].args[0])
        self.assertIn("remove bc", vm.run.call_args_list[6].args[0])
        vm.run.reset_mock()
        vm.run.side_effect = ["base\nbc\ntree"]
        with self.assertRaisesRegex(Failure, "already installed"):
            boot["check_package"](ctx, vm)
        vm.run.assert_called_once()

    def test_failed_qemu_startup_releases_resources(self):
        with tempfile.TemporaryDirectory() as tmp, patch("subprocess.Popen") as popen:
            proc = popen.return_value
            proc.poll.return_value = None
            with patch.object(VM, "_connect", side_effect=Failure("no monitor")) as connect:
                with self.assertRaisesRegex(Failure, "no monitor"):
                    VM(tmp, "failed")
            self.assertFalse(connect.call_args.args[0].parent.exists())
            self.assertTrue(popen.call_args.kwargs["stderr"].closed)
            proc.terminate.assert_called_once()
            proc.wait.assert_called_once()

    def test_launcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            qemu = d / "qemu-system-x86_64"
            qemu.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            qemu.chmod(0o755)
            env = dict(os.environ, ANDESITE_BUILD=tmp, PATH=tmp + os.pathsep + os.environ["PATH"])

            def launch(*args):
                return subprocess.run([LAUNCHER, "-s", *args], env=env, capture_output=True, text=True)

            self.assertIn("no image", launch().stderr)
            self.assertIn("cannot find", launch(d / "missing.iso").stderr)
            disk = d / "installed disk.qcow2"
            disk.touch()
            result = launch("-d", disk)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(f"file={disk},if=virtio", result.stdout)
            self.assertIn("hostfwd=tcp:127.0.0.1:2222-:22", result.stdout)
            self.assertNotIn("-cdrom", result.stdout)
            (d / "images").mkdir()
            old = d / "images/old.iso"
            new = d / "images/new image.iso"
            old.touch()
            new.touch()
            os.utime(old, (1, 1))
            self.assertIn(str(new), launch().stdout.splitlines())
            self.assertIn(str(old), launch(old).stdout.splitlines())

    @unittest.skipUnless(shutil.which("qemu-system-x86_64"), "needs QEMU and OVMF")
    def test_control_sockets_in_long_checkout(self):
        with tempfile.TemporaryDirectory() as tmp:
            for uefi in (False, True):
                with self.subTest(uefi=uefi):
                    with VM(Path(tmp) / ("nested-" * 18), "uefi" if uefi else "bios",
                            uefi=uefi, memory=256, extra=["-S"]) as vm:
                        path = Path(vm.qmp.getpeername())
                        self.assertTrue(path.is_socket())
                        self.assertFalse(vm.command("query-status")["running"])
                    self.assertFalse(path.exists())
                    self.assertIsNotNone(vm.proc.poll())
                    self.assertTrue(vm.qmp_file.closed)


if __name__ == "__main__":
    unittest.main()
