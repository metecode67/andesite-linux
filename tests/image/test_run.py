#!/usr/bin/env python3
"""Checks for image/run with stub QEMU and a temporary ANDESITE_BUILD tree."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
LAUNCHER = TOP / "image/run"

QEMU_STUB = """#!/usr/bin/env python3
import json, os, sys
from pathlib import Path

def split_options(arg):
    parts, cur, i = [], [], 0
    while i < len(arg):
        if arg[i] == "," and i + 1 < len(arg) and arg[i + 1] == ",":
            cur.append(",")
            i += 2
        elif arg[i] == ",":
            parts.append("".join(cur))
            cur = []
            i += 1
        else:
            cur.append(arg[i])
            i += 1
    parts.append("".join(cur))
    return parts

args = sys.argv[1:]
if os.environ.get("RUN_LOG"):
    with open(os.environ["RUN_LOG"], "a") as f:
        f.write(json.dumps(args) + "\\n")
capture = os.environ.get("RUN_CAPTURE")
if capture:
    for arg in args:
        opts = dict(part.split("=", 1) for part in split_options(arg) if "=" in part)
        if opts.get("if") == "pflash" and opts.get("file"):
            contents = Path(opts["file"]).read_bytes()  # both fixture paths must actually resolve
            if opts.get("readonly") != "on":
                Path(capture).write_bytes(contents)
"""

IMG_STUB = """#!/usr/bin/env python3
import json, os, sys
from pathlib import Path
args = sys.argv[1:]
if os.environ.get("IMG_LOG"):
    with open(os.environ["IMG_LOG"], "a") as f:
        f.write(json.dumps(args) + "\\n")
if args and args[0] == "create" and "--" in args:
    Path(args[args.index("--") + 1]).touch()
"""


def disk_drive(path):
    return f"file={str(path).replace(',', ',,')},if=virtio"


class RunTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite image,CODE-run.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        (self.build / "images").mkdir(parents=True)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        # env resolves this symlink even when the active interpreter path has spaces.
        (self.bin / "python3").symlink_to(sys.executable)
        self.qemu_log = self.root / "qemu.log"
        self.img_log = self.root / "qemu-img.log"
        self.capture = self.root / "captured-vars"
        for name, body in (("qemu-system-x86_64", QEMU_STUB), ("qemu-img", IMG_STUB)):
            path = self.bin / name
            path.write_text(body)
            path.chmod(0o755)

    def invoke(self, *args, env=None, script=LAUNCHER, status=0):
        for path in (self.qemu_log, self.img_log, self.capture):
            path.unlink(missing_ok=True)
        run_env = dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_NO_KVM="1",
                       PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
                       RUN_LOG=str(self.qemu_log), IMG_LOG=str(self.img_log), RUN_CAPTURE=str(self.capture))
        if env:
            run_env.update(env)
        cwd = self.root if script == LAUNCHER else script.parent
        result = subprocess.run([str(script), *map(str, args)], env=run_env, cwd=cwd,
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        qemu = [json.loads(line) for line in self.qemu_log.read_text().splitlines()] if self.qemu_log.exists() else []
        image = [json.loads(line) for line in self.img_log.read_text().splitlines()] if self.img_log.exists() else []
        return result, qemu, image

    def iso(self, name, mtime):
        path = self.build / "images" / name
        path.touch()
        os.utime(path, (mtime, mtime))
        return path

    def arg_after(self, args, option):
        return args[args.index(option) + 1]

    def test_newest_and_explicit_iso(self):
        old = self.iso("z-old.iso", 1)
        new = self.iso("a-new.iso", 10)
        _, runs, image = self.invoke()
        self.assertEqual(len(runs), 1)
        args = runs[0]
        self.assertEqual(self.arg_after(args, "-cdrom"), str(new))
        self.assertEqual(args[args.index("-boot") + 1], "once=d")
        self.assertIn("-cpu", args)
        self.assertIn("max,avx2=off", args)
        self.assertNotIn("-enable-kvm", args)
        self.assertNotIn("-nographic", args)
        self.assertIn("-vga", args)
        self.assertEqual(image, [])

        _, runs, _ = self.invoke(old)
        self.assertEqual(self.arg_after(runs[0], "-cdrom"), str(old))

        result, runs, _ = self.invoke(self.root / "missing.iso", status=1)
        self.assertIn("cannot find", result.stderr)
        self.assertEqual(runs, [])

    def test_serial_adds_nographic(self):
        iso = self.iso("live.iso", 1)
        _, runs, _ = self.invoke("-s", iso)
        args = runs[0]
        self.assertIn("-nographic", args)
        self.assertNotIn("-vga", args)
        self.assertEqual(self.arg_after(args, "-cdrom"), str(iso))

    def test_disk_created_only_with_iso_and_reused(self):
        disk = self.root / "new disk.qcow2"
        result, runs, image = self.invoke("-d", disk, status=1)
        self.assertIn("no image", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])
        self.assertFalse(disk.exists())

        iso = self.iso("installer.iso", 1)
        _, runs, image = self.invoke("-d", disk)
        self.assertEqual(image, [["create", "-f", "qcow2", "--", str(disk), "12G"]])
        self.assertTrue(disk.is_file())
        args = runs[0]
        self.assertIn(disk_drive(disk), args)
        self.assertEqual(self.arg_after(args, "-cdrom"), str(iso))

        iso.unlink()
        _, runs, image = self.invoke("-d", disk)
        self.assertEqual(image, [])
        args = runs[0]
        self.assertIn(disk_drive(disk), args)
        self.assertNotIn("-cdrom", args)
        self.assertNotIn("-boot", args)

    def test_disk_only_rejects_iso_and_missing_disk(self):
        disk = self.root / "installed.qcow2"
        disk.touch()
        iso = self.iso("installer.iso", 1)
        _, runs, image = self.invoke("-D", "-d", disk)
        self.assertEqual(image, [])
        args = runs[0]
        self.assertNotIn("-cdrom", args)
        self.assertNotIn("-boot", args)
        self.assertIn(disk_drive(disk), args)

        result, runs, image = self.invoke("-D", "-d", disk, iso, status=2)
        self.assertIn("-D needs an existing disk image (-d) and no ISO", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])

        missing = self.root / "missing.qcow2"
        result, runs, image = self.invoke("-D", "-d", missing, status=2)
        self.assertIn("-D needs an existing disk image (-d) and no ISO", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])
        self.assertFalse(missing.exists())

        result, runs, _ = self.invoke("-D", status=2)
        self.assertIn("-D needs an existing disk image (-d) and no ISO", result.stderr)
        self.assertEqual(runs, [])

    def test_commas_in_paths_and_extra_qemu_options(self):
        disk = self.root / "new,disk 1.qcow2"
        iso = self.iso("installer.iso", 1)
        _, runs, image = self.invoke("-d", disk, iso, "--", "-snapshot", "-name", "my guest")
        self.assertEqual(len(image), 1)
        self.assertTrue(disk.is_file())
        args = runs[0]
        self.assertIn(disk_drive(disk), args)
        self.assertEqual(self.arg_after(args, "-cdrom"), str(iso))
        self.assertEqual(args[-3:], ["-snapshot", "-name", "my guest"])

        # -- at the start still selects the newest ISO and forwards the rest.
        newer = self.iso("newest.iso", 20)
        _, runs, _ = self.invoke("--", "-snapshot")
        args = runs[0]
        self.assertEqual(self.arg_after(args, "-cdrom"), str(newer))
        self.assertEqual(args[-1], "-snapshot")

        _, runs, _ = self.invoke("-D", "-d", disk)
        args = runs[0]
        self.assertIn(disk_drive(disk), args)
        self.assertNotIn("-cdrom", args)

    def test_wrong_disk_arguments(self):
        directory = self.root / "a-directory"
        directory.mkdir()
        result, runs, _ = self.invoke("-d", directory, status=2)
        self.assertIn("not a disk image", result.stderr)
        self.assertEqual(runs, [])

        iso = self.iso("installer.iso", 1)
        result, runs, image = self.invoke("-d", iso, iso, status=2)
        self.assertIn("the disk and ISO must be different files", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])

        broken = self.root / "broken.qcow2"
        broken.symlink_to(self.root / "does-not-exist.qcow2")
        result, runs, image = self.invoke("-d", broken, iso, status=2)
        self.assertIn("not a disk image", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])

    def test_missing_image(self):
        result, runs, image = self.invoke(status=1)
        self.assertIn("no image; run: make iso", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])

    def patched_launcher(self, prefix):
        """image/run with /usr/share rooted in a temporary tree, to test OVMF without root."""
        # Run with this fixture as cwd: an absolute temp path must not become
        # shell source or a QEMU option. The real firmware candidates are fixed.
        script = prefix / "run"
        text = LAUNCHER.read_text().replace("/usr/share/", "./usr/share/")
        script.write_text(text)
        script.chmod(0o755)
        return script

    def test_uefi_ovmf_selection_and_escaped_vars_path(self):
        prefix = self.root / "ovmf-root"
        ovmf = prefix / "usr/share/OVMF"
        ovmf.mkdir(parents=True)
        (ovmf / "OVMF_CODE_4M.fd").write_bytes(b"CODE-4M")
        (ovmf / "OVMF_VARS_4M.fd").write_bytes(b"VARS-4M")
        (ovmf / "OVMF_CODE.fd").write_bytes(b"CODE-2M")
        (ovmf / "OVMF_VARS.fd").write_bytes(b"VARS-2M")
        script = self.patched_launcher(prefix)
        iso = self.iso("installer.iso", 1)
        tmp = self.root / "tmp,with,comma"
        tmp.mkdir()
        _, runs, image = self.invoke("-u", "-s", iso, script=script, env={"TMPDIR": str(tmp)})
        self.assertEqual(image, [])
        args = runs[0]
        self.assertEqual(self.arg_after(args, "-machine"), "q35")
        code_drive = "if=pflash,format=raw,readonly=on,file=./usr/share/OVMF/OVMF_CODE_4M.fd"
        self.assertIn(code_drive, args)
        pflash = [a for a in args if a.startswith("if=pflash,format=raw,file=")]
        self.assertEqual(len(pflash), 1)
        escaped = pflash[0].removeprefix("if=pflash,format=raw,file=")
        self.assertIn(str(tmp).replace(",", ",,"), escaped)
        self.assertEqual(self.capture.read_bytes(), b"VARS-4M")
        # The temporary VARS copy is removed when QEMU exits.
        vars_path = Path(escaped.replace(",,", ","))
        self.assertFalse(vars_path.exists())
        self.assertIn("-nographic", args)

        # The second candidate is used when the first pair is absent.
        (ovmf / "OVMF_CODE_4M.fd").unlink()
        (ovmf / "OVMF_VARS_4M.fd").unlink()
        _, runs, _ = self.invoke("-u", "-s", iso, script=script)
        args = runs[0]
        self.assertIn("if=pflash,format=raw,readonly=on,file=./usr/share/OVMF/OVMF_CODE.fd", args)
        self.assertEqual(self.capture.read_bytes(), b"VARS-2M")

    def test_missing_ovmf_is_an_error(self):
        prefix = self.root / "empty-ovmf-root"
        (prefix / "usr/share").mkdir(parents=True)
        script = self.patched_launcher(prefix)
        iso = self.iso("installer.iso", 1)
        result, runs, image = self.invoke("-u", iso, script=script, status=1)
        self.assertIn("OVMF is not installed", result.stderr)
        self.assertEqual(runs, [])
        self.assertEqual(image, [])

        # A CODE file without its VARS file is not usable either.
        ovmf = prefix / "usr/share/OVMF"
        ovmf.mkdir()
        (ovmf / "OVMF_CODE_4M.fd").write_bytes(b"code")
        result, runs, _ = self.invoke("-u", iso, script=script, status=1)
        self.assertIn("OVMF is not installed", result.stderr)
        self.assertEqual(runs, [])

    def test_help_and_bad_option(self):
        result, runs, _ = self.invoke("-h", status=0)
        self.assertIn("Start an image in QEMU", result.stdout)
        self.assertEqual(runs, [])
        result, runs, _ = self.invoke("-Z", status=2)
        self.assertIn("Start an image in QEMU", result.stderr)
        self.assertEqual(runs, [])


if __name__ == "__main__":
    unittest.main()
