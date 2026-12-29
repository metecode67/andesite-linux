"""Exercise the installer's storage plan without root or real block devices."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


LIB = Path(__file__).resolve().parents[2] / "src/installer"
SCRIPT = LIB / "andesite-install"

# All paths and device names are synthetic. Record the requested operations
# rather than running any installer command, even when CI runs as root.
STUBS = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
MODE=manual
BOOT_DISK=none
live_disk() { echo /dev/live; }
disk_bytes() { echo 8589934592; }
device_info() {
    case $1 in
        /dev/data|/dev/live) echo "$1 0 disk" ;;
        /dev/data[1-4]|/dev/live1) echo "$1 0 part" ;;
        /dev/by-id/root) echo "/dev/data1 0 part" ;;
        /dev/ro) echo "$1 1 disk" ;;
        *) return 1 ;;
    esac
}
lsblk() {
    case $2 in
        NAME) echo "$4"; [[ $4 != /dev/live1 ]] || echo /dev/live ;;
        MOUNTPOINT) echo "${BUSY-}" ;;
        *) exit 90 ;;
    esac
}
blkid() {
    case $2 in
        UUID) echo "id-${5##*/}" ;;
        TYPE) if [[ $5 == /dev/data2 ]]; then echo "${SWAP_TYPE-swap}"; else echo ext4; fi ;;
        *) exit 91 ;;
    esac
}
must() { echo "$*"; }
run() { exit 92; }
fail() { echo "$*" >&2; exit 1; }
'''


class Answers(unittest.TestCase):
    def parse(self, data, *, success=True):
        cmd = STUBS + r'''
PROGRESS=1
read_answers -
printf '%s\n' "$USER_FULLNAME" "$HOSTNAME" "$USER_PASSWORD"
'''
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        r = subprocess.run(["bash", "-c", cmd], env=env, input=data,
                           text=True, capture_output=True, timeout=5)
        self.assertEqual(r.returncode, 0 if success else 1, r.stderr)
        return r.stdout

    def test_quoted_and_literal_values(self):
        data = '# note\r\nUSER_FULLNAME="Çağla Kaya"\r\nHOSTNAME=rock\nUSER_PASSWORD=" a $HOME \\ x "'
        self.assertEqual(self.parse(data), "Çağla Kaya\nrock\n a $HOME \\ x \n")

    def test_size_limit_and_nul(self):
        self.assertIn("andesite", self.parse("#" * 65535))
        for data in ("#" * 65536, "HOSTNAME=abc\0def"):
            self.assertIn("ERROR - is not an answer file", self.parse(data, success=False))

    def test_parse_errors(self):
        for data, problem in (("DISK=one\nDISK=two", "duplicate setting DISK"),
                              ("NO_SUCH_KEY=private", "unknown setting NO_SUCH_KEY"),
                              ("private", "not KEY=value")):
            with self.subTest(problem=problem):
                error = self.parse(data, success=False)
                self.assertTrue(error.startswith("ERROR "))
                self.assertIn(problem, error)
                self.assertNotIn("private", error)

    def test_invalid_options_do_not_enter_interactive_mode(self):
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        for args in (["--check"], ["--progress"], ["--answers", ""],
                     ["--answers", "a", "--answers", "b"]):
            r = subprocess.run(["bash", SCRIPT, *args], env=env, stdin=subprocess.DEVNULL,
                               capture_output=True, text=True, timeout=5)
            self.assertEqual(r.returncode, 2, r.stderr)
            self.assertIn("Usage:", r.stderr)


class Storage(unittest.TestCase):
    def shell(self, commands, *, success=True):
        with tempfile.TemporaryDirectory() as target:
            env = dict(os.environ, ANDESITE_TARGET=target, ANDESITE_INSTALL_LIB=str(LIB))
            r = subprocess.run(["bash", "-c", STUBS + commands], env=env,
                               text=True, capture_output=True, timeout=5)
        self.assertEqual(r.returncode, 0 if success else 1, r.stderr)
        return r.stdout.strip()

    def plan(self, mounts, before=""):
        return self.shell(f"{before}\nMOUNTS='{mounts}'\nvalidate_layout")

    def test_layout(self):
        self.assertEqual(self.plan("/dev/data2:swap:keep /dev/data1:/:ext4 /dev/data3:/home:keep"), "")
        for mp in ("relative", "/../tmp", "/home/..", "/./boot", "/var//lib", "/boot/", "/home/*", ""):
            with self.subTest(mp=mp):
                self.assertIn("invalid mount point", self.plan(f"/dev/data1:/:ext4 /dev/data2:{mp}:ext4"))
        self.assertIn("assigned to /", self.plan("/dev/data1:/home:keep"))
        self.assertIn("unknown action", self.plan("/dev/data1:/:mkswap"))

    def test_efi_partition_requires_fat(self):
        for action in ("ext4", "keep"):
            with self.subTest(action=action):
                error = self.plan(f"/dev/data1:/boot/efi:{action} /dev/data3:/:ext4")
                self.assertIn("FAT file system", error)

    def test_duplicate_assignments(self):
        for other in ("/dev/data1:/home:keep", "/dev/by-id/root:/boot:ext4", "/dev/data3:/:ext4"):
            with self.subTest(other=other):
                self.assertIn("more than once", self.plan(f"/dev/data1:/:ext4 {other}"))

    def test_unavailable_devices(self):
        self.assertIn("not a block device", self.plan("/dev/missing:/:ext4"))
        self.assertIn("live system", self.plan("/dev/live1:/:ext4"))
        self.assertIn("live system", self.plan("/dev/data1:/:ext4", "BOOT_DISK=/dev/live"))
        self.assertIn("read-only", self.plan("/dev/ro:/:ext4"))
        for mounted in ("/mnt", "[SWAP]"):
            self.assertIn("mounted", self.plan("/dev/data1:/:ext4", f"BUSY='{mounted}'"))
        self.assertIn("cannot check mounts", self.plan("/dev/data1:/:ext4", "lsblk() { [[ $2 == NAME ]]; }"))

    def test_console_keymaps(self):
        catalog = LIB.parents[1] / "packages/andesite-base/files/keyboards"
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        rows = [line.split("\t")[-1] for line in catalog.read_text().splitlines() if line and line[0] != "#"]
        self.assertIn("colemak/en-latin9", rows)
        self.assertIn("trq", rows)
        cmd = STUBS + 'for key in "$@"; do valid_keymap "$key" || echo "$key"; done'
        bad = ["../map", "a/../map", "/tmp/map", "-a", "a//b", "."]
        result = subprocess.run(["bash", "-c", cmd, "test", *rows, *bad], env=env, text=True,
                                capture_output=True, check=True, timeout=5)
        self.assertEqual(result.stdout.splitlines(), bad)

    def test_disk_mode(self):
        cmd = "MODE=disk; PROFILE=desktop; DISK=/dev/data; "
        self.assertEqual(self.shell(cmd + "validate_layout"), "")
        self.assertIn("8 GiB", self.shell(cmd + "disk_bytes() { echo 8589934591; }; validate_layout"))
        self.assertIn("whole disk", self.shell(cmd + "DISK=/dev/data1; validate_layout"))
        self.assertIn("live system", self.shell(cmd + "DISK=/dev/live; validate_layout"))
        self.assertEqual(self.shell("part /dev/nvme0n1 4; part /dev/sda 3"), "/dev/nvme0n1p4\n/dev/sda3")

    def test_keep_never_formats_swap(self):
        mounts = "/dev/data1:/:keep /dev/data2:swap:keep"
        self.assertIn("not swap", self.plan(mounts, "SWAP_TYPE=ext4"))
        self.assertIn("keep or mkswap", self.plan(mounts.replace("swap:keep", "swap:ext4")))
        log = self.shell(f"MOUNTS='{mounts}'; mount_manual; echo \"$FSTAB\"")
        self.assertNotIn("mkswap", log)
        self.assertIn("UUID=id-data2 none swap defaults 0 0", log)
        # A device may have changed since the plan was checked.
        log = self.shell(f"MOUNTS='{mounts}'; SWAP_TYPE=ext4; mount_manual", success=False)
        self.assertNotIn("mkswap", log)

    def test_new_swap_requires_explicit_format(self):
        mounts = "/dev/data2:swap:mkswap /dev/data3:/home:keep /dev/data1:/:keep"
        self.assertEqual(self.plan(mounts, "SWAP_TYPE=ext4"), "")
        log = self.shell(f"MOUNTS='{mounts}'; mount_manual; echo \"SWAP=$SWAP\"")
        self.assertEqual(log.count("mkswap /dev/data2"), 1)
        self.assertLess(log.index("mount /dev/data1 "), log.index("mount /dev/data3 "))
        self.assertIn("SWAP=0", log)


if __name__ == "__main__":
    unittest.main()
