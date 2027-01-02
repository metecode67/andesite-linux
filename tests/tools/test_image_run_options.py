#!/usr/bin/env python3
"""Exercise image/run option handling, validation and QEMU argument building."""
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

IMG_STUB = """#!{python}
import json, os, sys
from pathlib import Path
args = sys.argv[1:]
with open(os.environ["IMG_LOG"], "a") as f:
    f.write(json.dumps(args) + "\\n")
if args and args[0] == "create" and "--" in args:
    Path(args[args.index("--") + 1]).touch()
"""


class ImageRunOptions(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-image-run-options.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        self.images = self.build / "images"
        self.images.mkdir(parents=True)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.qemu_log = self.root / "qemu.log"
        self.img_log = self.root / "qemu-img.log"
        for name, body in (("qemu-system-x86_64", QEMU_STUB), ("qemu-img", IMG_STUB)):
            path = self.bin / name
            path.write_text(body.format(python=sys.executable))
            path.chmod(0o755)

    def invoke(self, *args, env=None, status=0):
        for log in (self.qemu_log, self.img_log):
            log.unlink(missing_ok=True)
        run_env = os.environ.copy()
        run_env.pop("ANDESITE_SSH_PORT", None)
        run_env.update(
            ANDESITE_BUILD=str(self.build),
            ANDESITE_NO_KVM="1",
            PATH=str(self.bin) + os.pathsep + run_env["PATH"],
            RUN_LOG=str(self.qemu_log),
            IMG_LOG=str(self.img_log),
        )
        if env:
            run_env.update(env)
        result = subprocess.run([str(RUN), *map(str, args)], env=run_env,
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        return result, self.read_log(self.qemu_log), self.read_log(self.img_log)

    @staticmethod
    def read_log(path):
        if not path.exists():
            return []
        return [json.loads(line) for line in path.read_text().splitlines()]

    def iso(self, name, mtime=1):
        path = self.images / name
        path.write_text("iso")
        os.utime(path, (mtime, mtime))
        return path

    @staticmethod
    def arg(args, option):
        return args[args.index(option) + 1]

    def test_newest_iso_is_selected_automatically(self):
        old = self.iso("z-old.iso", 1)
        new = self.iso("a-new.iso", 10)
        (self.images / "newer.txt").write_text("not an ISO")
        (self.images / "directory.iso").mkdir()

        _, runs, images = self.invoke()
        self.assertEqual(len(runs), 1)
        self.assertEqual(images, [])
        args = runs[0]
        self.assertEqual(self.arg(args, "-cdrom"), str(new))
        self.assertEqual(self.arg(args, "-boot"), "once=d")
        self.assertNotEqual(self.arg(args, "-cdrom"), str(old))
        self.assertEqual(self.arg(args, "-cpu"), "max,avx2=off")
        self.assertNotIn("-enable-kvm", args)

    def test_explicit_iso_and_serial_options(self):
        old = self.iso("z-old.iso", 1)
        self.iso("a-new.iso", 10)

        _, runs, images = self.invoke("-s", old)
        self.assertEqual(len(runs), 1)
        self.assertEqual(images, [])
        args = runs[0]
        self.assertEqual(self.arg(args, "-cdrom"), str(old))
        self.assertIn("-nographic", args)
        self.assertNotIn("-vga", args)

    def test_no_iso_and_missing_explicit_iso_fail_before_qemu(self):
        result, runs, images = self.invoke(status=1)
        self.assertIn("no image; run: make iso", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])

        missing = self.root / "missing.iso"
        result, runs, images = self.invoke(missing, status=1)
        self.assertIn("cannot find", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])

    def test_disk_only_validation_and_existing_disk_boot(self):
        disk = self.root / "installed.qcow2"
        disk.write_text("disk")
        iso = self.iso("installer.iso", 1)
        missing = self.root / "missing.qcow2"

        _, runs, images = self.invoke("-D", "-d", disk)
        self.assertEqual(len(runs), 1)
        self.assertEqual(images, [])
        args = runs[0]
        self.assertNotIn("-cdrom", args)
        self.assertNotIn("-boot", args)
        self.assertEqual(self.arg(args, "-drive"), f"file={disk},if=virtio")

        for args, disk_path in (
            (("-D", "-d", disk, iso), disk),
            (("-D", "-d", missing), missing),
            (("-D",), None),
        ):
            with self.subTest(args=args):
                result, runs, images = self.invoke(*args, status=2)
                self.assertIn("-D needs an existing disk image (-d) and no ISO", result.stderr)
                self.assertEqual(runs, [])
                self.assertEqual(images, [])
                if disk_path is not None:
                    self.assertEqual(disk_path.exists(), disk_path == disk)

    def test_new_disk_created_only_with_iso_and_existing_disk_reused(self):
        disk = self.root / "new disk.qcow2"

        # Without an ISO there is nothing to install, so no disk is created.
        result, runs, images = self.invoke("-d", disk, status=1)
        self.assertIn("no image; run: make iso", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])
        self.assertFalse(disk.exists())

        iso = self.iso("installer.iso", 1)
        _, runs, images = self.invoke("-d", disk)
        self.assertEqual(images, [["create", "-f", "qcow2", "--", str(disk), "12G"]])
        self.assertTrue(disk.is_file())
        args = runs[0]
        self.assertEqual(self.arg(args, "-drive"), f"file={disk},if=virtio")
        self.assertEqual(self.arg(args, "-cdrom"), str(iso))

        iso.unlink()
        _, runs, images = self.invoke("-d", disk)
        self.assertEqual(images, [])
        args = runs[0]
        self.assertEqual(self.arg(args, "-drive"), f"file={disk},if=virtio")
        self.assertNotIn("-cdrom", args)
        self.assertNotIn("-boot", args)

    def test_commas_in_disk_paths_are_escaped(self):
        disk = self.root / "new,disk 1.qcow2"
        iso = self.iso("installer.iso", 1)
        escaped = str(disk).replace(",", ",,")
        self.assertNotEqual(escaped, str(disk))

        _, runs, images = self.invoke("-d", disk, iso)
        self.assertEqual(images, [["create", "-f", "qcow2", "--", str(disk), "12G"]])
        self.assertEqual(self.arg(runs[0], "-drive"), f"file={escaped},if=virtio")

        # Existing disks are also escaped, and qemu-img is not called again.
        _, runs, images = self.invoke("-d", disk, iso)
        self.assertEqual(images, [])
        self.assertEqual(self.arg(runs[0], "-drive"), f"file={escaped},if=virtio")

    def test_qemu_options_after_separator_are_passed_through(self):
        iso = self.iso("installer.iso", 1)
        extra = ["-snapshot", "-name", "my guest"]
        _, runs, _ = self.invoke(iso, "--", *extra)
        args = runs[0]
        self.assertEqual(self.arg(args, "-cdrom"), str(iso))
        self.assertEqual(args[-3:], extra)

        # "--" before the ISO position still auto-selects the newest ISO.
        newer = self.iso("newest.iso", 20)
        _, runs, _ = self.invoke("--", *extra)
        args = runs[0]
        self.assertEqual(self.arg(args, "-cdrom"), str(newer))
        self.assertEqual(args[-3:], extra)
        self.assertNotIn("-nographic", args)

    def test_invalid_disk_arguments_fail_before_qemu(self):
        iso = self.iso("installer.iso", 1)
        directory = self.root / "disk-dir"
        directory.mkdir()
        result, runs, images = self.invoke("-d", directory, status=2)
        self.assertIn("not a disk image", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])

        link = self.root / "dangling.qcow2"
        link.symlink_to(self.root / "missing.qcow2")
        result, runs, images = self.invoke("-d", link, status=2)
        self.assertIn("not a disk image", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])

        result, runs, images = self.invoke("-d", iso, iso, status=2)
        self.assertIn("the disk and ISO must be different files", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])

        result, runs, images = self.invoke("-x", status=2)
        self.assertEqual(runs, [])
        self.assertEqual(images, [])
        self.assertIn("Start an image in QEMU", result.stderr)


if __name__ == "__main__":
    unittest.main()
