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
    def probe(self, data):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        vm = VM.__new__(VM)
        vm.name, vm.dir = "display", Path(tmp.name)
        vm.command = lambda cmd, filename: Path(filename).write_bytes(data)
        return vm

    def test_probe_pixel_boundaries(self):
        # The first colour starts with whitespace. It is part of the image.
        data = bytearray(b"\n\x20\x40" * 98)
        data[-3:] = b"\n\x20\x41"
        vm = self.probe(b"P6\n98 1\n255\n" + data)
        self.assertEqual(vm.colors("probe"), 2)
        self.assertEqual(list(vm.dir.iterdir()), [])

    def test_scaled_screen_probes(self):
        w, h = 640, 480
        data = bytearray(w * h * 3)
        for y in (105, 451 + 14):
            offset = ((h * y // 800) * w + w // 2) * 3
            data[offset:offset + 3] = bytes([244, 128, 45])
        vm = self.probe(b"P6\n640 480\n255\n" + data)
        self.assertTrue(vm.is_splash())
        self.assertTrue(vm.accent_at(640, 451))
        self.assertFalse(vm.accent_at(650, 451))
        self.assertEqual(list(vm.dir.iterdir()), [])

    def test_bad_screendump(self):
        for data in (b"", b"P6\n0 0\n255\n", b"P6\n800 600\n255\nabc"):
            vm = self.probe(data)
            with self.subTest(data=data), self.assertRaisesRegex(Failure, "display.*screendump"):
                vm.is_splash()
            self.assertEqual(list(vm.dir.iterdir()), [])

    def test_console_wait_times_out_on_a_stuck_splash(self):
        vm = self.probe(b"")
        vm.proc = SimpleNamespace(poll=lambda: None)
        vm.colors, vm.is_splash, vm.screenshot = Mock(return_value=250), Mock(return_value=True), Mock()
        with patch("vm.time.monotonic", side_effect=[0, 1, 1000]), patch("vm.time.sleep"):
            with self.assertRaisesRegex(Failure, "console"):
                vm.wait_picture("console", 90, at_least=3, skip_splash=True)
        vm.screenshot.assert_called_once_with("console-timeout")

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

    def test_first_start_desktop(self):
        output = ("grace-pc\nuid=1000(grace) gid=1000(grace) groups=1000(grace),10(wheel)\n"
                  "'dock'\n/usr/share/zoneinfo/America/New_York\norca-running\nscreen-reader=true\n"
                  "setup-complete\n")
        vm = Mock()
        vm.name = "first-start"
        vm._read.return_value = None
        vm.expect.side_effect = lambda pattern, timeout: VM.expect(vm, pattern, timeout)

        def check_session(text):
            vm.buf = text
            with patch("time.sleep"):
                boot["check_first_start_desktop"](vm)

        check_session(output)
        command = vm.type.call_args_list[0].args[0]
        self.assertIn("pgrep -u $(id -u) -f '/usr/bin/[o]rca([[:space:]]|$)'", command)
        self.assertIn("2>&1 | doas tee /dev/ttyS0 >/dev/null", command)
        subprocess.run(["bash", "-n", "-c", command], check=True)
        for before, after in (("'dock'", "'taskbar'"), ("uid=1000(grace)", "uid=1001(tess)"),
                              (",10(wheel)", ""), ("New_York", "Istanbul"), ("setup-complete", ""),
                              ("orca-running", ""), ("orca-running", "not-orca-running"),
                              ("screen-reader=true", "screen-reader=false"), ("screen-reader=true", "")):
            with self.subTest(before=before), self.assertRaises(Failure):
                check_session(output.replace(before, after))

    def test_failed_qemu_startup_releases_resources(self):
        with tempfile.TemporaryDirectory() as tmp, patch("subprocess.Popen") as popen:
            proc = popen.return_value
            proc.poll.return_value = None
            with patch.object(VM, "_connect", side_effect=Failure("no monitor")) as connect:
                with self.assertRaisesRegex(Failure, "no monitor"):
                    VM(tmp, "failed", disks=["disk, 1.qcow2"])
            self.assertTrue(any("file=disk,, 1.qcow2," in arg for arg in popen.call_args.args[0]))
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
            create = d / "qemu-img"
            create.write_text('#!/bin/sh\ntest "$1 $2 $3 $4 $6" = "create -f qcow2 -- 12G" && touch -- "$5"\n')
            create.chmod(0o755)
            env = dict(os.environ, ANDESITE_BUILD=".", ANDESITE_NO_KVM="1", PATH=tmp + os.pathsep + os.environ["PATH"])

            def launch(*args):
                return subprocess.run([LAUNCHER, "-s", *args], cwd=d, env=env, capture_output=True, text=True, timeout=10)

            self.assertEqual(launch("-h").returncode, 0)
            self.assertIn("no image", launch().stderr)
            self.assertIn("no image", launch("-d", "new.qcow2").stderr)
            self.assertFalse((d / "new.qcow2").exists())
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
            result = launch("--", "-name", "my guest")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("./images/new image.iso", result.stdout.splitlines())
            self.assertEqual(result.stdout.splitlines()[-2:], ["-name", "my guest"])
            self.assertNotIn("-enable-kvm", result.stdout)
            self.assertIn(str(old), launch(old).stdout.splitlines())
            disk = "new disk,1.qcow2"
            self.assertEqual(launch("-D", "-d", disk).returncode, 2)
            self.assertEqual(launch("-d", "images").returncode, 2)
            self.assertEqual(launch("-d", new).returncode, 2)
            (d / "broken").symlink_to(disk)
            self.assertEqual(launch("-d", "broken").returncode, 2)
            self.assertFalse((d / disk).exists())
            result = launch("-d", disk, "images/old.iso", "--", "-snapshot")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue((d / disk).is_file())
            self.assertIn("file=new disk,,1.qcow2,if=virtio", result.stdout)
            self.assertIn("once=d", result.stdout)
            self.assertIn("images/old.iso", result.stdout.splitlines())
            self.assertEqual(result.stdout.splitlines()[-1], "-snapshot")
            self.assertEqual(launch("-D", "-d", disk, old).returncode, 2)
            result = launch("-D", "-d", disk, "--", "-snapshot")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn("-cdrom", result.stdout)
            self.assertIn("-drive", result.stdout)
            self.assertEqual(result.stdout.splitlines()[-1], "-snapshot")

    @unittest.skipUnless(shutil.which("qemu-system-x86_64"), "needs QEMU and OVMF")
    def test_control_sockets_in_long_checkout(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp) / ("nested, " * 18)
            work.mkdir()
            image = work / "live, test.iso"
            image.write_bytes(bytes(1024 * 1024))
            for uefi in (False, True):
                with self.subTest(uefi=uefi):
                    with VM(work, "uefi" if uefi else "bios", iso=None if uefi else image,
                            usb=image if uefi else None, uefi=uefi, memory=256, extra=["-S"]) as vm:
                        path = Path(vm.qmp.getpeername())
                        self.assertTrue(path.is_socket())
                        self.assertFalse(vm.command("query-status")["running"])
                        self.assertIn(str(image), [b["inserted"]["file"] for b in vm.command("query-block") if "inserted" in b])
                    self.assertFalse(path.exists())
                    self.assertIsNotNone(vm.proc.poll())
                    self.assertTrue(vm.qmp_file.closed)


if __name__ == "__main__":
    unittest.main()
