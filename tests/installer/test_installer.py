"""Exercise the installer's storage plan without root or real block devices."""
import os
from pathlib import Path
import shlex
import signal
import subprocess
import tempfile
import time
import unittest


LIB = Path(__file__).resolve().parents[2] / "src/installer"
SCRIPT = LIB / "andesite-install"

# All paths and device names are synthetic. Record the requested operations
# rather than running any installer command, even when CI runs as root.
STUBS = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
LOG="${ANDESITE_TARGET:-/tmp}/andesite-install-test.log"
MODE=manual
BOOT_DISK=none
uefi() { return 1; }
live_disk() { echo /dev/live; }
disk_bytes() { echo 8589934592; }
command() {
    # Test the plan independently of the host's installed file system tools.
    if [[ $1 == -v && ( $2 == mkfs.* || $2 == mkswap ) ]]; then
        [[ $2 != "${MISSING_TOOL-}" ]]
    else
        builtin command "$@"
    fi
}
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
        NAME)
            case $4 in
                /dev/live1) printf '%s\n' "$4" /dev/live ;;
                /dev/by-id/root) printf '%s\n' /dev/data1 /dev/data ;;
                /dev/data[1-4]) printf '%s\n' "$4" /dev/data ;;
                *) echo "$4" ;;
            esac ;;
        NAME,TYPE)
            [[ -z ${TOPOLOGY_FAIL-} ]] || return 1
            printf '%s\n' "${TOPOLOGY-/dev/data1 part
/dev/data disk}" ;;
        MOUNTPOINT) echo "${BUSY-}" ;;
        *) exit 90 ;;
    esac
}
blkid() {
    case $2 in
        UUID) echo "id-${5##*/}" ;;
        TYPE)
            case $5 in
                /dev/data2) echo "${SWAP_TYPE-swap}" ;;
                /dev/data4) echo "${FAT_TYPE-vfat}" ;;
                *) echo ext4 ;;
            esac ;;
        *) exit 91 ;;
    esac
}
must() { echo "$*"; }
run() { exit 92; }
fail() { echo "$*" >&2; exit 1; }
'''


def keyboard_fixture(root):
    """Write small keyboard catalogs and return the environment pointing at them."""
    root = Path(root)
    catalog = root / "keyboards"
    catalog.write_text(
        "# Keyboard layouts: name, XKB layout, XKB variant, keymap of the text console.\n"
        "English (US)\tus\t\tus\n"
        "English (US, Dvorak)\tus\tdvorak\tdvorak\n"
        "English (US, Colemak)\tus\tcolemak\tcolemak/en-latin9\n"
        "German\tde\t\tde-latin1\n"
        "German (Neo 2)\tde\tneo\tneo\n"
        "French\tfr\tbepo\tfr-bepo\n")
    maps = root / "keymaps"
    for path in ("i386/qwerty/us.map.gz", "i386/qwertz/de.map.gz", "i386/qwertz/de-latin1.map.gz",
                 "i386/qwertz/neo.map.gz", "i386/qwerty/extra.map.gz",
                 "i386/qwerty/colemak/en-latin9.map.gz", "i386/qwerty/include/hidden.map.gz"):
        f = maps / path
        f.parent.mkdir(parents=True, exist_ok=True)
        f.touch()
    rules = root / "evdev.lst"
    rules.write_text(
        "! model\n  pc105 Generic 105-key PC\n\n"
        "! layout\n  us English (US)\n  de German\n  fr French\n  gb English (UK)\n\n"
        "! variant\n  intl us: English (US, international)\n  dvorak us: English (US, Dvorak)\n"
        "  colemak us: English (US, Colemak)\n  nodeadkeys de: German (no dead keys)\n"
        "  neo de: German (Neo 2)\n  bepo fr: French (Bepo)\n")
    return {"ANDESITE_KEYBOARDS": str(catalog), "ANDESITE_KBD_KEYMAPS": str(maps),
            "ANDESITE_XKB_RULES": str(rules)}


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

    def test_shipped_answer_template_requires_disk_and_password(self):
        # Parse the exact shipped template. A ready-to-run answer file bypasses
        # the interactive erase prompt, so neither value may be preselected.
        cmd = STUBS + r'''
read_answers answers.example <"$ANDESITE_INSTALL_LIB/answers.example"
[[ -z $DISK && -z $USER_PASSWORD ]] || exit 1
# Avoid probing host devices, accounts or media.
valid_user() { return 0; }
check_profile() { return 0; }
TIMEZONE=UTC
validate
DISK=/dev/data USER_PASSWORD=fixture-only
errors=$(validate)
[[ -z $errors ]] || { echo "$errors" >&2; exit 1; }
'''
        with tempfile.TemporaryDirectory() as tmp:
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), **keyboard_fixture(tmp))
            r = subprocess.run(["bash", "-c", cmd], env=env, text=True,
                               capture_output=True, timeout=5)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("DISK is empty", r.stdout)
        self.assertIn("needs a password", r.stdout)

    def test_invalid_options_do_not_enter_interactive_mode(self):
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        for args in (["--check"], ["--progress"], ["--answers", ""],
                     ["--answers", "a", "--answers", "b"]):
            r = subprocess.run(["bash", SCRIPT, *args], env=env, stdin=subprocess.DEVNULL,
                               capture_output=True, text=True, timeout=5)
            self.assertEqual(r.returncode, 2, r.stderr)
            self.assertIn("Usage:", r.stderr)


class ScreenReader(unittest.TestCase):
    """Whoever needs speech to install needs it at the first login as well."""

    def configure(self, value, user="ada"):
        with tempfile.TemporaryDirectory() as target:
            t = Path(target)
            (t / "etc/andesite").mkdir(parents=True)
            for name in ("fstab", "hosts", "vconsole.conf", "group"):
                (t / "etc" / name).write_text("")
            cmd = STUBS + r'''
PROFILE=desktop FSTAB= KEYMAP= TIMEZONE=UTC HOSTNAME=rock
T=$ANDESITE_TARGET
in_target() { echo "$*"; }
set_password() { :; }
run() { "$@"; }
configure_system
'''
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), ANDESITE_TARGET=target, SCREEN_READER=value)
            cmd = cmd.replace("PROFILE=", f"SCREEN_READER={value}\nUSER_NAME={user}\nPROFILE=", 1)
            r = subprocess.run(["bash", "-c", cmd], env=env, text=True, capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            return {str(p.relative_to(t)): p.read_text() for p in t.rglob("keyfile")}, r.stdout, (t / "etc/andesite/first-start").exists()

    def test_on(self):
        files, commands, _ = self.configure("yes")
        self.assertEqual(set(files), {"home/ada/.config/glib-2.0/settings/keyfile", "var/lib/greeter/config/glib-2.0/settings/keyfile"})
        for text in files.values():
            self.assertTrue(text.startswith("[org/andesite/desktop]\n"))
            self.assertIn("\nscreen-reader=true\n", text)
        self.assertIn("chown -R greeter: /var/lib/greeter\n", commands)

    def test_on_for_the_first_start(self):
        files, _, first_start = self.configure("yes", user="")
        self.assertEqual(list(files), ["var/lib/greeter/config/glib-2.0/settings/keyfile"])
        self.assertTrue(first_start)

    def test_off(self):
        files, _, _ = self.configure("no")
        self.assertEqual(list(files), ["home/ada/.config/glib-2.0/settings/keyfile"])
        self.assertNotIn("screen-reader", "".join(files.values()))

    def test_answer(self):
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        r = subprocess.run(["bash", "-c", STUBS + "SCREEN_READER=maybe\nvalidate"], env=env, text=True, capture_output=True, timeout=5)
        self.assertIn("SCREEN_READER must be yes or no", r.stdout)


class KeymapMenu(unittest.TestCase):
    def menu(self, catalog, *, cancelled=False, keymap="de", selected="us", fallback=True):
        # Source actual installer functions, then redirect only the two
        # catalog reads and intercept the UI and loadkeys. Never change a
        # real keyboard or run any installer/storage action.
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t / "catalog").write_text(catalog)
            maps = t / "keymaps"
            maps.mkdir()
            if fallback:
                for path in ("a/us.map.gz", "a/extra.map.gz",
                             "b/extra.map.gz", "b/zzz.map.gz", "b/include/hidden.map.gz"):
                    f = maps / path
                    f.parent.mkdir(parents=True, exist_ok=True)
                    f.touch()
            harness = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
KEYMAP=$FIXTURE_KEYMAP
awk() {
    [[ ${@: -1} == /usr/share/andesite/keyboards ]] || exit 90
    command awk "${@:1:$#-1}" "$MARK/catalog"
}
find() {
    [[ $1 == /usr/share/kbd/keymaps ]] || exit 91
    shift; command find "$MARK/keymaps" "$@"
}
printf() {
    if [[ $1 == '%-32s %s' || ( $1 == -v && ${3-} == '%-32s %s' ) ]]; then
        if [[ $BASHPID == $$ ]]; then builtin printf 'parent\n' >> "$MARK/format"
        else builtin printf 'child\n' >> "$MARK/format"; fi
    fi
    builtin printf "$@"
}
ui_menu() {
    builtin printf '%s\0' "$@" > "$MARK/menu"
    REPLY=$FIXTURE_REPLY
    return "$FIXTURE_STATUS"
}
loadkeys() { builtin printf '%s\0' "$@" > "$MARK/load"; }
ask_keymap
status=$?
builtin printf '%s\n%s\n' "$status" "$KEYMAP"
'''
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), MARK=str(t),
                       FIXTURE_KEYMAP=keymap, FIXTURE_REPLY=selected,
                       FIXTURE_STATUS="1" if cancelled else "0")
            r = subprocess.run(["bash", "-c", harness], env=env, capture_output=True,
                               text=True, timeout=5, check=True)
            menu = (t / "menu").read_bytes().decode().split("\0")[:-1] if (t / "menu").exists() else []
            load = (t / "load").read_bytes().decode().split("\0")[:-1] if (t / "load").exists() else []
            formats = (t / "format").read_text().splitlines() if (t / "format").exists() else []
            return menu, load, formats, r.stdout.splitlines()

    def test_named_layout_labels_are_formatted_in_the_menu_shell(self):
        catalog = ("# catalog\n"
                   "English (US)\tus\t\tus\n"
                   "First duplicate\tde\t\tde\n"
                   "Second duplicate\tde\tother\tde\n"
                   "Nested layout\tus\tcolemak\tcolemak/en-latin9\n"
                   "No console layout\tx\t\t\n")
        menu, load, formats, result = self.menu(catalog, keymap="", selected="extra")
        self.assertEqual(menu[:3], ["-f", "-d", "us"])
        self.assertEqual(menu[5:], [
            "us", "%-32s %s" % ("English (US)", "us"),
            "de", "%-32s %s" % ("First duplicate", "de"),
            "en-latin9", "%-32s %s" % ("Nested layout", "en-latin9"),
            "extra", "extra", "zzz", "zzz",
        ])
        self.assertEqual(formats, ["parent"] * 3)
        self.assertEqual(load, ["-q", "extra"])
        self.assertEqual(result, ["0", "extra"])

    def test_fallback_only_and_empty_catalog(self):
        menu, load, formats, result = self.menu("# empty\n")
        self.assertEqual(menu[5:], ["extra", "extra", "us", "us", "zzz", "zzz"])
        self.assertEqual(load, ["-q", "us"])
        self.assertEqual(formats, [])
        self.assertEqual(result, ["0", "us"])
        menu, load, formats, result = self.menu("# empty\n", fallback=False)
        self.assertEqual((menu, load, formats), ([], [], []))
        self.assertEqual(result, ["0", "de"])

    def test_cancel_keeps_previous_layout_without_loading_anything(self):
        catalog = (LIB.parents[1] / "packages/andesite-base/files/keyboards").read_text()
        menu, load, formats, result = self.menu(catalog, cancelled=True, keymap="de")
        self.assertEqual(menu[:3], ["-f", "-d", "de"])
        self.assertEqual(load, [])
        self.assertEqual(result, ["1", "de"])
        self.assertGreater(len(formats), 40)
        self.assertTrue(all(f == "parent" for f in formats))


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

    def test_empty_target_uses_live_repositories_for_both_steps(self):
        calls = self.shell(r"""
find_repo() { REPO=; }
quarry() { echo "$*"; }
run() { "$@"; }
PROFILE=minimal
check=1
prepare_packages || exit 1
check=
prepare_packages || exit 1
install_packages
""").splitlines()
        self.assertEqual(len(calls), 2)
        self.assertIn("--repo-dir /etc/quarry.d --dry-run -- install", calls[0])
        self.assertIn("--repo-dir /etc/quarry.d -- install", calls[1])
        self.assertEqual(calls[0].split(" -- install ")[1], calls[1].split(" -- install ")[1])

    def test_layout(self):
        self.assertEqual(self.plan("/dev/data2:swap:keep /dev/data1:/:ext4 /dev/data3:/home:keep"), "")
        for mp in ("relative", "/../tmp", "/home/..", "/./boot", "/var//lib", "/boot/", "/home/*", ""):
            with self.subTest(mp=mp):
                self.assertIn("invalid mount point", self.plan(f"/dev/data1:/:ext4 /dev/data2:{mp}:ext4"))
        self.assertIn("assigned to /", self.plan("/dev/data1:/home:keep"))
        self.assertIn("unknown action", self.plan("/dev/data1:/:mkswap"))

    def test_runtime_mounts_are_reserved(self):
        for base in ("/dev", "/proc", "/sys", "/run"):
            for path in (base, base + "/subdir"):
                with self.subTest(path=path):
                    error = self.plan(f"/dev/data1:/:ext4 /dev/data3:{path}:ext4")
                    self.assertIn("invalid mount point", error)
            self.assertEqual(self.plan(f"/dev/data1:/:ext4 /dev/data3:{base}-data:keep"), "")

    def test_fat_root_rejected_before_formatting(self):
        self.assertIn("FAT", self.plan("/dev/data1:/:vfat"))
        for kind in ("vfat", "msdos", "exfat"):
            with self.subTest(kind=kind):
                self.assertIn("FAT", self.plan("/dev/data4:/:keep", f"FAT_TYPE={kind}"))
        self.assertEqual(self.plan("/dev/data1:/:keep /dev/data4:/efi:keep"), "")

    def test_missing_formatter_rejects_whole_plan(self):
        for spec, tool in (("/:ext4", "mkfs.ext4"), ("/efi:vfat", "mkfs.fat"),
                           ("/home:btrfs", "mkfs.btrfs"), ("/home:xfs", "mkfs.xfs"),
                           ("swap:mkswap", "mkswap")):
            with self.subTest(tool=tool):
                layout = "/dev/data3:" + spec
                if spec != "/:ext4":
                    layout = "/dev/data1:/:ext4 " + layout
                self.assertEqual(self.plan(layout), "")
                self.assertIn(tool, self.plan(layout, f"MISSING_TOOL={tool}"))
        self.assertEqual(self.plan("/dev/data1:/:keep", "MISSING_TOOL=mkfs.ext4"), "")

    def test_efi_partition_requires_fat(self):
        for path in ("/boot/efi", "/efi"):
            with self.subTest(path=path):
                for action in ("ext4", "keep"):
                    error = self.plan(f"/dev/data1:{path}:{action} /dev/data3:/:ext4")
                    self.assertIn("FAT file system", error)
                for spec in (f"/dev/data1:{path}:vfat", f"/dev/data4:{path}:keep"):
                    self.assertEqual(self.plan(f"{spec} /dev/data3:/:ext4", "uefi() { return 0; }"), "")

    def test_uefi_layout_checked_before_installation(self):
        root = "/dev/data1:/:ext4"
        self.assertEqual(self.plan(root), "")
        for disk in ("none", "/dev/data", ""):
            with self.subTest(boot_disk=disk):
                error = self.plan(root, f"uefi() {{ return 0; }}; BOOT_DISK={disk}")
                self.assertIn("EFI system partition", error)
        error = self.plan(f"{root} /dev/data3:/boot/efi:vfat /dev/data4:/efi:keep")
        self.assertIn("only one EFI system partition", error)

    def test_duplicate_assignments(self):
        for other in ("/dev/data1:/home:keep", "/dev/by-id/root:/boot:ext4", "/dev/data3:/:ext4"):
            with self.subTest(other=other):
                self.assertIn("more than once", self.plan(f"/dev/data1:/:ext4 {other}"))

    def test_overlapping_storage(self):
        disk = "/dev/data:/:ext4"
        child = "/dev/by-id/root:/home:keep"
        for layout in (f"{disk} {child}", f"{child} {disk}"):
            with self.subTest(layout=layout):
                self.assertIn("cannot both be used", self.plan(layout))
        self.assertEqual(self.plan("/dev/data1:/:ext4 /dev/data3:/home:keep"), "")
        self.assertIn("cannot check the parent", self.plan(disk, "lsblk() { return 1; }"))

    def test_unavailable_devices(self):
        self.assertIn("not a block device", self.plan("/dev/missing:/:ext4"))
        self.assertIn("live system", self.plan("/dev/live1:/:ext4"))
        self.assertIn("live system", self.plan("/dev/data1:/:ext4", "BOOT_DISK=/dev/live"))
        self.assertIn("read-only", self.plan("/dev/ro:/:ext4"))
        for mounted in ("/mnt", "[SWAP]"):
            self.assertIn("mounted", self.plan("/dev/data1:/:ext4", f"BUSY='{mounted}'"))
        self.assertIn("cannot check mounts", self.plan("/dev/data1:/:ext4", "lsblk() { [[ $2 == NAME ]] && echo \"$4\"; }"))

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

    def test_manual_bios_target_before_writes(self):
        # Exercise the real post-package-preflight path. Stop at the first
        # storage operation and record the actual target carried forward.
        start = r"""
BOOT_DISK=
MOUNTS=/dev/by-id/root:/:keep
LOG=$T/log
progress() { :; }
prepare_packages() { :; }
fail() { echo "$*"; exit 1; }
mount_manual() { echo "prepare: $BOOT_DISK"; exit 0; }
"""
        self.assertEqual(self.shell(start + "do_install"), "prepare: /dev/data")
        # A layered root still has one containing disk, even if it occurs twice.
        stacked = "TOPOLOGY='/dev/dm-0 lvm\n/dev/data1 part\n/dev/data disk\n/dev/data2 part\n/dev/data disk'; "
        self.assertEqual(self.shell(start + stacked + "do_install"), "prepare: /dev/data")
        # The topology can change between initial validation and installation.
        ambiguous = "TOPOLOGY='/dev/dm-0 lvm\n/dev/data1 part\n/dev/data disk\n/dev/other1 part\n/dev/other disk'; "
        for setting in (ambiguous, "TOPOLOGY='/dev/data disk'; ", "TOPOLOGY_FAIL=yes; "):
            with self.subTest(setting=setting):
                out = self.shell(start + "validate_layout; " + setting + "do_install", success=False)
                self.assertIn("BIOS boot disk", out)
                self.assertNotIn("prepare:", out)
        # Even a unique inferred disk must pass the same final whole-device
        # safety checks as a disk explicitly named in an answer file.
        for disk, error in (("/dev/ro", "read-only"), ("/dev/live", "live system")):
            with self.subTest(disk=disk):
                setting = f"TOPOLOGY='/dev/data1 part\n{disk} disk'; "
                out = self.shell(start + setting + "do_install", success=False)
                self.assertIn(error, out)
                self.assertNotIn("prepare:", out)
        # An explicit whole disk or 'none' does not depend on inference.
        self.assertEqual(self.shell(start + ambiguous + "BOOT_DISK=/dev/data; do_install"), "prepare: /dev/data")
        self.assertEqual(self.shell(start + ambiguous + "BOOT_DISK=none; do_install"), "prepare: none")
        # Explicit targets bypass topology inference, not device validation.
        for disk, error in (("/dev/missing", "not a block device"),
                            ("/dev/data1", "not a whole disk"),
                            ("/dev/ro", "read-only"), ("/dev/live", "live system")):
            with self.subTest(explicit=disk):
                out = self.shell(start + f"BOOT_DISK={disk}; do_install", success=False)
                self.assertIn(error, out)
                self.assertNotIn("prepare:", out)
        # Under UEFI the validated ESP is sufficient when BIOS inference is ambiguous.
        efi = "uefi() { return 0; }; MOUNTS+=' /dev/data4:/efi:keep'; "
        self.assertEqual(self.shell(start + ambiguous + efi + "do_install"), "prepare: none")

    def test_whole_filesystem_is_not_a_bios_loader_target(self):
        self.assertIn("BIOS boot", self.plan("/dev/data:/:ext4", "BOOT_DISK=/dev/data"))
        self.assertEqual(self.plan("/dev/data:/:ext4", "BOOT_DISK=none"), "")

    def test_disk_mode(self):
        cmd = "MODE=disk; PROFILE=desktop; DISK=/dev/data; "
        self.assertEqual(self.shell(cmd + "validate_layout"), "")
        self.assertIn("8 GiB", self.shell(cmd + "disk_bytes() { echo 8589934591; }; validate_layout"))
        self.assertIn("whole disk", self.shell(cmd + "DISK=/dev/data1; validate_layout"))
        self.assertIn("live system", self.shell(cmd + "DISK=/dev/live; validate_layout"))
        self.assertEqual(self.shell("part /dev/nvme0n1 4; part /dev/sda 3"), "/dev/nvme0n1p4\n/dev/sda3")

    def test_encrypted_disk_minimum_includes_separate_boot_partition(self):
        for profile, gib in (("minimal", 2), ("standard", 3), ("desktop", 8)):
            with self.subTest(profile=profile):
                plain_min = gib << 30
                encrypted_min = (gib + 1) << 30
                setup = f"MODE=disk; PROFILE={profile}; DISK=/dev/data; "
                def plan(encrypt, size):
                    return self.shell(setup + f"ENCRYPT={encrypt}; "
                                      f"disk_bytes() {{ echo {size}; }}; validate_layout")
                self.assertEqual(plan("no", plain_min), "")
                self.assertIn(f"{gib} GiB", plan("no", plain_min - 1))
                self.assertIn(f"{gib + 1} GiB", plan("yes", plain_min))
                self.assertIn(f"{gib + 1} GiB", plan("yes", encrypted_min - 1))
                self.assertEqual(plan("yes", encrypted_min), "")

    def test_encryption_space_is_checked_before_any_disk_preparation(self):
        out = self.shell(r"""
MODE=disk PROFILE=minimal DISK=/dev/data ENCRYPT=yes
disk_bytes() { echo 2147483648; }
prepare_packages() { :; }
progress() { :; }
partition_disk() { echo prepare; exit 0; }
fail() { echo "$*"; exit 1; }
do_install
""", success=False)
        self.assertIn("3 GiB", out)
        self.assertNotIn("prepare", out)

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

    def test_kernel_options_are_written_literally(self):
        """Quotes, backslashes, shell characters and & must not corrupt /etc/default/grub."""
        value = 'acpi_osi="Windows 2020" x&y \\ \'q | keep $HOME console=ttyS0,115200'
        with tempfile.TemporaryDirectory() as target:
            t = Path(target)
            (t / "etc/default").mkdir(parents=True)
            (t / "etc/andesite").mkdir(parents=True)
            (t / "etc/default/grub").write_text(
                'GRUB_TIMEOUT=4\nGRUB_CMDLINE_LINUX=""\nGRUB_CMDLINE_LINUX_DEFAULT="quiet splash"\n'
                '#GRUB_TERMINAL="console serial"\n#GRUB_SERIAL_COMMAND="serial --unit=0 --speed=115200"\n')
            cmd = STUBS + r'''
T=$ANDESITE_TARGET
KERNEL_OPTIONS=$KERNEL_OPTIONS_VALUE
CRYPT_DEV=
BOOT_DISK=none
in_target() { :; }
mountpoint() { return 1; }
install_boot
'''
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), ANDESITE_TARGET=target, KERNEL_OPTIONS_VALUE=value)
            r = subprocess.run(["bash", "-c", cmd], env=env, text=True, capture_output=True, timeout=5)
            self.assertEqual(r.returncode, 0, r.stderr)
            grub = t / "etc/default/grub"
            text = grub.read_text()
            self.assertIn('GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"', text)
            self.assertIn('GRUB_TERMINAL="console serial"', text)
            self.assertIn('GRUB_SERIAL_COMMAND="serial --unit=0 --speed=115200"', text)
            read = subprocess.run(["bash", "-c", '. "$1"; printf "%s" "$GRUB_CMDLINE_LINUX"', "test", str(grub)],
                                  text=True, capture_output=True, timeout=5)
            self.assertEqual(read.returncode, 0, read.stderr)
            self.assertEqual(read.stdout, value)

    def test_new_swap_requires_explicit_format(self):
        mounts = "/dev/data2:swap:mkswap /dev/data3:/home:keep /dev/data1:/:keep"
        self.assertEqual(self.plan(mounts, "SWAP_TYPE=ext4"), "")
        log = self.shell(f"MOUNTS='{mounts}'; mount_manual; echo \"SWAP=$SWAP\"")
        self.assertEqual(log.count("mkswap /dev/data2"), 1)
        self.assertLess(log.index("mount /dev/data1 "), log.index("mount /dev/data3 "))
        self.assertIn("SWAP=0", log)


    def test_partition_disk_gpt_plans_and_wipe_order(self):
        # Never use a conventional /dev path, even with most commands mocked.
        # partition_disk probes for real block nodes before calling cryptsetup directly.
        with tempfile.TemporaryDirectory(prefix="andesite-test-disks-") as devices:
            self.partition_plans(Path(devices))

    def partition_plans(self, devices):
        for disk, resolved, encrypt in (
            (devices / "disk", devices / "disk", False),
            (devices / "by-id/ata-disk", devices / "nvme0n1", True),
        ):
            with self.subTest(disk=disk, encrypt=encrypt):
                prefix = f"{resolved}{'p' if encrypt else ''}"
                last = 4 if encrypt else 3
                out = self.shell(f'''
requested={shlex.quote(str(disk))}
resolved={shlex.quote(str(resolved))}
prefix={shlex.quote(prefix)}
readlink() {{ [[ $# == 3 && $1 == -f && $2 == -- && $3 == "$requested" ]] || return 90; printf '%s\\n' "$resolved"; }}
lsblk() {{ [[ $* == "-nrpo NAME $resolved" ]] || return 90; printf '%s\\n' "$resolved" "${{prefix}}1" "${{prefix}}2"; }}
sleep() {{ :; }}
# The fake listing and sfdisk script are insufficient protection if the
# installer unexpectedly gets as far as formatting. These calls cannot run.
forbidden() {{ printf '%s\\n' "UNEXPECTED disk operation" >&2; return 94; }}
cryptsetup() {{ forbidden; }}
wipefs() {{ forbidden; }}
mkfs.fat() {{ forbidden; }}
mkfs.ext4() {{ forbidden; }}
mount() {{ forbidden; }}
partprobe() {{ forbidden; }}
udevadm() {{ forbidden; }}
run() {{ echo "RUN $*"; }}
sfdisk() {{ printf 'SFDISK_ARGS %s\\n' "$*"; cat; }}
fail() {{ echo "FAIL $*"; cat "$LOG"; exit 1; }}
DISK=$requested
printf 'LAST_PART %s\\n' "$(part "$resolved" {last})"
ENCRYPT={'yes' if encrypt else 'no'}
PASSPHRASE=secret
partition_disk
''', success=False)
                lines = out.splitlines()
                for expected in (f"LAST_PART {prefix}{last}", f"RUN wipefs -a {prefix}1", f"RUN wipefs -a {prefix}2",
                                 f"wipefs -a {resolved}", f"RUN partprobe {resolved}",
                                 "RUN udevadm settle --timeout=20",
                                 f"SFDISK_ARGS --wipe always --wipe-partitions always {resolved}"):
                    self.assertIn(expected, lines)
                self.assertLess(lines.index(f"RUN wipefs -a {prefix}1"), lines.index(f"wipefs -a {resolved}"))
                self.assertLess(lines.index(f"RUN wipefs -a {prefix}2"), lines.index(f"wipefs -a {resolved}"))
                for text in ("label: gpt", "BIOS boot", "EFI system", "Andesite root"):
                    self.assertIn(text, out)
                if encrypt:
                    for text in ("Andesite boot", "size=1GiB", "BC13C2FF", "CA7D7CCB"):
                        self.assertIn(text, out)
                else:
                    self.assertNotIn("Andesite boot", out)
                    self.assertNotIn("size=1GiB", out)
                    self.assertIn("4F68BCE3", out)
                self.assertIn(f"FAIL The new partitions of {resolved} did not appear.", out)
                self.assertNotIn("UNEXPECTED disk operation", out)
                # The partition suffix check was reached using real shell -b,
                # but every possible path inside the private directory is absent.
                self.assertFalse(Path(f"{prefix}{last}").exists())

    def test_mount_manual_formats_and_fstab(self):
        out = self.shell(r'''
blkid() {
    case $2 in
        UUID) echo "id-${5##*/}" ;;
        TYPE) case $5 in /dev/data3) echo btrfs ;; /dev/data4) echo vfat ;; *) echo ext4 ;; esac ;;
    esac
}
MOUNTS='/dev/data4:/boot/efi:keep /dev/data3:/boot:btrfs /dev/data1:/:ext4'
mount_manual
printf 'FSTAB:\n%s' "$FSTAB"
printf 'ROOT:%s MOUNTED:%s\n' "$ROOT_DEV" "$MOUNTED"
''')
        lines = out.splitlines()
        self.assertIn("mkfs.ext4 -q -F /dev/data1", lines)
        self.assertIn("mkfs.btrfs -f /dev/data3", lines)
        self.assertFalse(any(line.startswith("mkfs.fat") for line in lines))
        self.assertLess(out.index("mount /dev/data1 "), out.index("mount /dev/data3 "))
        self.assertLess(out.index("mount /dev/data3 "), out.index("mount /dev/data4 "))
        self.assertIn("UUID=id-data1 / ext4 rw,relatime 0 1", lines)
        self.assertIn("UUID=id-data3 /boot btrfs rw,relatime 0 2", lines)
        self.assertIn("UUID=id-data4 /boot/efi vfat rw,nofail,umask=0077 0 2", lines)
        self.assertIn("ROOT:/dev/data1 MOUNTED:1", lines)

    def test_make_swap_sizes_and_room(self):
        def swap(value, free, ram):
            return self.shell(f'''
df() {{ printf 'Filesystem 1M used avail capacity mounted\\nfs 0 0 {free} 0% /\\n'; }}
awk() {{ if [[ "$*" == *MemTotal* ]]; then echo {ram}; else command awk "$@"; fi; }}
# No real allocation: verify mkswap gets an empty, private temporary file.
# Test the generic path even if the test machine's temporary directory is Btrfs.
stat() {{
    if [[ $1 == -f ]]; then echo ext2/ext3; else command stat "$@"; fi
}}
run() {{ "$@"; }}
mkswap() {{
    [[ $# == 4 && $1 == --file && $2 == --size &&
       $4 == "$T/"* && -f $4 && ! -s $4 && $(stat -c %a "$4") == 600 ]] || return 93
    printf '%s\\n' "$3" > "$4"
}}
FSTAB=
SWAP={value}
make_swap
printf 'FSTAB:%s:|\\n' "$FSTAB"
if [[ -e $T/swapfile ]]; then printf 'created: '; cat "$T/swapfile"; fi
cat "$LOG" 2>/dev/null || true
''')
        for value, free, ram, expected in (
            ("auto", 100000, 8192, "4096MiB"),
            ("auto", 100000, 2048, "2048MiB"),
            ("auto", 4096, 8192, "512MiB"),
            ("auto", 100000, 100, None),
            ("0", 100000, 8192, None),
            ("512", 2000, 8192, "512MiB"),
            ("5000", 20000, 8192, "5000MiB"),
        ):
            with self.subTest(value=value, free=free, ram=ram):
                out = swap(value, free, ram)
                if expected is None:
                    self.assertNotIn("/swapfile", out)
                    self.assertNotIn("created:", out)
                else:
                    self.assertIn("created: " + expected, out.splitlines())
                    self.assertIn("/swapfile none swap defaults 0 0", out)
        out = swap("512", 1000, 8192)
        self.assertNotIn("/swapfile", out)
        self.assertIn("no room for 512 MiB of swap", out)

    def test_swapfile_never_replaces_an_existing_path(self):
        setup = r'''
SWAP=1 FSTAB=
df() { printf 'fs 1M used avail\nfs 0 0 1000\n'; }
run() { printf 'UNEXPECTED: %s\n' "$*"; return 1; }
fail() { echo "$*"; exit 1; }
'''
        for prepare in ('echo existing > "$T/swapfile"', 'ln -s missing "$T/swapfile"',
                        'mkdir "$T/swapfile"'):
            with self.subTest(prepare=prepare):
                out = self.shell(setup + prepare + "\nmake_swap", success=False)
                self.assertIn("/swapfile already exists", out)
                self.assertNotIn("UNEXPECTED", out)
        untouched = self.shell(setup + """
echo existing > "$T/swapfile"
SWAP=0
make_swap
printf 'fstab=[%s] file=%s' "$FSTAB" "$(cat "$T/swapfile")"
""")
        self.assertEqual(untouched, "fstab=[] file=existing")

    def test_swapfile_failure_leaves_no_partial_file_or_fstab_entry(self):
        out = self.shell(r'''
SWAP=1 FSTAB=
df() { printf 'fs 1M used avail\nfs 0 0 1000\n'; }
stat() { echo ext2/ext3; }
run() { "$@"; }
mkswap() { printf 'partial header' > "${!#}"; return 1; }
fail() { echo "failure: $*"; exit 1; }
remaining() {
    shopt -s nullglob dotglob
    files=("$T"/*)
    printf 'left %s files, fstab=[%s]\n' "${#files[@]}" "$FSTAB"
}
trap remaining EXIT
make_swap
''', success=False)
        self.assertIn("failure:", out)
        self.assertIn("left 0 files, fstab=[]", out)

    def test_btrfs_swapfile_clears_inherited_compression_before_nocow(self):
        # Mirror the pinned kernel's forbidden flag transitions. No real
        # ioctl, filesystem or swap operation is performed here. Include a
        # path containing both C and c so it cannot stand in for file flags.
        setup = r"""
SWAP=1 FSTAB=
T="$T/Contains compression"
mkdir -- "$T"
df() { printf 'fs 1M used avail\nfs 0 0 1000\n'; }
run() { "$@"; }
fail() { echo "failure: $*"; exit 1; }
remaining() {
    shopt -s nullglob dotglob
    files=("$T"/*)
    printf 'left %s files, fstab=[%s]\n' "${#files[@]}" "$FSTAB"
}
trap remaining EXIT
stat() {
    [[ $# == 5 && "$*" == "-f -c %T -- "* && $5 == "$T/"* ]] || return 93
    [[ ${FAILURE-} != stat ]] || return 1
    echo btrfs
}
# chattr changes are allowed only on the new, empty inode.
chattr() {
    [[ $# == 3 && $2 == -- && $3 == "$T/swapfile."* && ! -s $3 ]] || return 93
    printf 'flags operation %s\n' "$1"
    case $1 in
        -cm) [[ ${FAILURE-} != clear ]] || return 1
             flags=${flags//[cm]/-} ;;
        +C) [[ $flags != *[cm]* && ${FAILURE-} != set ]] || return 1
            [[ ${FAILURE-} == silent ]] || flags=C ;;
        *) return 93 ;;
    esac
}
lsattr() {
    [[ $# == 2 && $1 == -- && $2 == "$T/swapfile."* ]] || return 93
    [[ ${FAILURE-} != read ]] || return 1
    if [[ ${FAILURE-} == read-after && -s $2 ]]; then return 1; fi
    printf '%s %s\n' "$flags" "$2"
}
mkswap() {
    [[ $# == 4 && $1 == --file && $2 == --size && $3 == 1MiB &&
       $4 == "$T/swapfile."* && ! -s $4 ]] || return 93
    # Upstream mkswap attempts NOCOW, but ignores EINVAL when old flags
    # include c or m. It can format such a file and exit successfully.
    [[ $flags == *[cm]* || ${FAILURE-} == drop ]] && flags=c
    printf 'formatted\n'
    printf 'swap' > "$4"
}
"""
        for inherited in ("c", "m", "C", "-"):
            with self.subTest(inherited=inherited):
                out = self.shell(setup + f"\nflags={inherited}; make_swap")
                self.assertLess(out.index("flags operation -cm"),
                                out.index("flags operation +C"))
                self.assertLess(out.index("flags operation +C"), out.index("formatted"))
                self.assertIn("left 1 files, fstab=[/swapfile none swap defaults 0 0", out)
        for failure in ("stat", "clear", "set", "read", "silent", "drop", "read-after"):
            with self.subTest(failure=failure):
                out = self.shell(setup + f"\nflags=c FAILURE={failure}; make_swap", success=False)
                self.assertIn("failure:", out)
                self.assertIn("left 0 files, fstab=[]", out)
                if failure not in ("drop", "read-after"):
                    self.assertNotIn("formatted", out)

    def test_mount_kernel_mounts_required_trees(self):
        out = self.shell(r'''
run() { echo "RUN $*"; }
mount_kernel
''')
        for expected in ("mount -t proc proc ", "mount --rbind /sys ", "mount --rbind /dev ",
                         "mount -t tmpfs -o mode=0755 tmpfs ", "RUN mount --bind /run/udev "):
            self.assertIn(expected, out)
        self.assertEqual(out.count("RUN mount --make-rslave"), 2)
        first_slave = out.index("RUN mount --make-rslave")
        second_slave = out.index("RUN mount --make-rslave", first_slave + 1)
        self.assertLess(out.index("mount --rbind /sys "), first_slave)
        self.assertLess(first_slave, out.index("mount --rbind /dev "))
        self.assertLess(out.index("mount --rbind /dev "), second_slave)

    def test_install_packages_sets_kernel_hook_guard(self):
        out = self.shell(r'''
REPO_ARGS=(--repo /repo)
INSTALL_LIST=(base vim)
run() { echo "RUN $*"; }
install_packages
test -f "$T/etc/andesite/no-kernel-hook" && echo GUARD
''')
        lines = out.splitlines()
        self.assertEqual(len(lines), 2)
        self.assertTrue(lines[0].startswith("RUN quarry --yes --root "))
        self.assertTrue(lines[0].endswith(" --repo /repo -- install base vim"))
        self.assertEqual(lines[1], "GUARD")

    def test_select_packages_adds_firmware_cryptsetup_and_extras(self):
        standard = [word for line in (LIB / "profiles/standard").read_text().splitlines()
                    for word in line.split("#", 1)[0].split()]
        out = self.shell(r'''
cat() {
    case "$*" in *"/sys/bus/pci/devices/"*) echo 0x8086 ;; *) command cat "$@" ;; esac
}
find_repo() { :; }
REPO="$T/repo"
PROFILE=standard
ENCRYPT=yes
PACKAGES="vim htop"
select_packages
printf 'ARGS=%s\n' "${REPO_ARGS[*]}"
printf 'LIST=%s\n' "${INSTALL_LIST[*]}"
''')
        self.assertRegex(out, r"(?m)^ARGS=--repo .*?/repo$")
        self.assertIn("LIST=" + " ".join(standard + ["linux-firmware-intel", "cryptsetup", "vim", "htop"]), out)

        minimal = [word for line in (LIB / "profiles/minimal").read_text().splitlines()
                   for word in line.split("#", 1)[0].split()]
        out = self.shell(r'''
cat() { echo 0x8086; }
find_repo() { :; }
REPO="$T/repo"
PROFILE=minimal
ENCRYPT=yes
PACKAGES=
select_packages
printf 'LIST=%s\n' "${INSTALL_LIST[*]}"
''')
        self.assertIn("LIST=" + " ".join(minimal + ["cryptsetup"]), out)

        for bad in ("-vim", "./vim.qpk", "tools/vim"):
            with self.subTest(package=bad):
                out = self.shell(f'''
find_repo() {{ :; }}
REPO="$T/repo"
PROFILE=minimal
PACKAGES='{bad}'
select_packages 2>&1
echo "rc=$?"
''')
                self.assertIn(f"Expected a repository package name, got {bad}", out)
                self.assertIn("rc=1", out)

    def test_prepare_packages_network_and_local(self):
        preamble = r'''
select_packages() { find_repo; REPO_ARGS=(--repo "$REPO"); INSTALL_LIST=(core vim); }
quarry() { echo "QUARRY $*"; }
'''
        self.assertEqual(self.shell(preamble + "REPO=https://example.invalid/r\ncheck=1\nprepare_packages\n"), "")
        out = self.shell(preamble + "REPO=https://example.invalid/r\ncheck=\nprepare_packages\n")
        self.assertIn("--repo https://example.invalid/r", out)
        self.assertIn("--dry-run", out)
        self.assertIn("-- install core vim", out)
        self.assertNotIn("--download-only", out)

        out = self.shell(preamble + "REPO=/srv/local\ncheck=1\nprepare_packages\n")
        self.assertIn("--repo /srv/local", out)
        self.assertIn("--download-only", out)
        self.assertIn("-- install core vim", out)

        out = self.shell(preamble + "REPO=file:///srv/local\ncheck=1\nprepare_packages\n")
        self.assertIn("--repo /srv/local", out)
        self.assertIn("--download-only", out)

    def test_print_disks_interface(self):
        out = self.shell(r'''
lsblk() {
    case "$*" in
        "-dnbpo NAME,SIZE,TYPE,RO,MODEL")
            printf '%s\n' \
                '/dev/data 34359738368 disk 0 Model A' \
                '/dev/live 34359738368 disk 0 Live Disk' \
                '/dev/loop0 34359738368 disk 0 Loop' \
                '/dev/zram0 34359738368 disk 0 Zram' \
                '/dev/ro 34359738368 disk 1 Read Only' \
                '/dev/small 100000000 disk 0 Small' ;;
        "-nro FSTYPE,LABEL /dev/data") printf 'ext4 root\n\n' ;;
        *) exit 90 ;;
    esac
}
printf 'LIST\n'; list_disks
printf 'DISKS\n'; print_disks
''')
        self.assertEqual(out.splitlines(), [
            "LIST",
            "/dev/data 34359738368 disk 0 Model A",
            "/dev/live 34359738368 disk 0 Live Disk",
            "DISKS",
            "/dev/data\t34359738368\tModel A\troot (ext4)",
        ])

    def test_confirmation_requires_erase_in_disk_mode(self):
        setup = r'''
lsblk() { printf 'ext4 8G old\n'; }
ans="$T/ans"
printf 'wrong\nERASE\n' > "$ans"
n=0
ui_input() { n=$((n + 1)); REPLY=$(sed -n "${n}p" "$ans"); echo "INPUT:$1"; }
ui_yesno() { printf 'YESNO:%s\n%s\n' "$2" "$3"; return 0; }
HOSTNAME=rock TIMEZONE=Europe/Istanbul KEYMAP=us USER_NAME=ada ROOT_PASSWORD=root
'''
        out = self.shell(setup + "MODE=disk DISK=/dev/data ENCRYPT=yes\nconfirm && echo CONFIRMED\n")
        self.assertIn("EVERYTHING ON /dev/data WILL BE ERASED.", out)
        self.assertIn("It now has these file systems:", out)
        self.assertIn("ext4 8G old", out)
        self.assertIn("User        ada, and root", out)
        self.assertEqual(out.count("INPUT:Last question"), 2)
        self.assertIn("CONFIRMED", out)

        declined = self.shell(setup + "MODE=disk DISK=/dev/data\nui_yesno() { return 1; }\nif confirm; then echo CONFIRMED; else echo DECLINED; fi\n")
        self.assertIn("DECLINED", declined)
        self.assertNotIn("INPUT:Last question", declined)
        self.assertNotIn("CONFIRMED", declined)

        manual = self.shell(setup + "MODE=manual MOUNTS=/dev/data1:/:ext4\nui_yesno() { printf \"YESNO:%s\\n%s\\n\" \"$2\" \"$3\"; return 0; }\nconfirm && echo CONFIRMED\n")
        self.assertIn("Partitions marked with a format will be erased.", manual)
        self.assertNotIn("EVERYTHING ON", manual)
        self.assertNotIn("INPUT:Last question", manual)
        self.assertIn("CONFIRMED", manual)


class WriteFailures(unittest.TestCase):
    """A target that fills up must stop the install, not be called a success."""

    def run_target(self, setup, commands):
        with tempfile.TemporaryDirectory() as target:
            setup(Path(target))
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), ANDESITE_TARGET=target)
            return subprocess.run(["bash", "-c", STUBS + commands], env=env,
                                  text=True, capture_output=True, timeout=5)

    def test_configuration_write_failure_is_not_ignored(self):
        def setup(t):
            (t / "etc").mkdir()
            for name in ("fstab", "hosts", "vconsole.conf", "group"):
                (t / "etc" / name).write_text("")
            (t / "etc/fstab.new").mkdir()  # cannot be replaced by a file
        r = self.run_target(setup, r'''
PROFILE=standard FSTAB="UUID=id / ext4 rw 0 1"$'\n' KEYMAP=us XKB_LAYOUT=us XKB_VARIANT= LANGUAGE= HOSTNAME=rock TIMEZONE=UTC
T=$ANDESITE_TARGET
in_target() { echo "$*"; }
set_password() { :; }
configure_system
''')
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("Cannot write /etc/fstab", r.stderr)

    def test_boot_configuration_write_failure_stops_before_initramfs(self):
        def setup(t):
            (t / "etc/default").mkdir(parents=True)
            (t / "etc/andesite").mkdir(parents=True)
            (t / "etc/mkinitramfs.conf").write_text("CRYPTSETUP=auto\n")
            (t / "etc/mkinitramfs.conf.new").mkdir()
            (t / "etc/default/grub").write_text('GRUB_CMDLINE_LINUX=""\n')
        r = self.run_target(setup, r'''
T=$ANDESITE_TARGET
KERNEL_OPTIONS=
CRYPT_DEV=/dev/data4
BOOT_DISK=none
in_target() { echo "in_target $*"; }
mountpoint() { return 1; }
install_boot
''')
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("Cannot write /etc/mkinitramfs.conf", r.stderr)
        self.assertNotIn("in_target", r.stdout)


class PackageProgress(unittest.TestCase):
    def install(self, records, *, exit_code=0, mode="progress", split=False, inherited=False, chatty=False, flood=False, repo="/fixture/repo"):
        # Run only the package phase of the actual backend. All storage,
        # mounting and later installation actions are intercepted.
        with tempfile.TemporaryDirectory() as tmp:
            m = Path(tmp)
            (m / "target/usr").mkdir(parents=True)
            quarry = m / "quarry"
            quarry.write_text(r'''#!/bin/bash
printf '%s\n' "$@" > "$MARK/args"
if [[ $TEST_SPLIT == yes ]]; then
    printf 'progress\t50'
    command sleep 1.1
    printf '.0\t0\tSplit line\n'
fi
cat "$MARK/records"
if [[ $TEST_INHERITED == yes ]]; then
    (
        trap '' PIPE
        deadline=$((SECONDS + 6))
        while ((SECONDS < deadline)); do
            if [[ -e "$MARK/advanced" ]]; then
                printf 'installer advanced\n' > "$MARK/events"
                exit 0
            fi
            if [[ $TEST_FLOOD == yes ]]; then
                printf 'inherited flood %04070d\n' 0 2>/dev/null || command sleep 0.01
            else
                if [[ $TEST_CHATTY == yes ]]; then printf 'inherited diagnostic\n' 2>/dev/null || :; fi
                command sleep 0.03
            fi
        done
        printf 'timeout\n' > "$MARK/events"
    ) &
fi
printf 'simulated hook diagnostic\n' >&2
printf 'progress\t99.0\t0\tNot a Quarry event\n' >&2
printf ':: (1/2) installing Not a Quarry count\n:: (2/2) installing Not a Quarry count\n' >&2
command sleep 0.05
exit "$TEST_STATUS"
''')
            quarry.chmod(0o755)
            (m / "records").write_text(records)
            harness = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
LOG=$MARK/install.log
T=$MARK/target
MODE=manual PROFILE=standard BOOT_DISK=none REPO=$TEST_REPO
prepare_packages() { :; }
validate_layout() { :; }
mountpoint() { return 1; }
mount_manual() { :; }
make_swap() { :; }
mount_kernel() { :; }
ui_progress_start() { :; }
ui_progress() { printf 'PROGRESS %s %s\n' "$2" "${STEPS[$1]:-Done}"; }
printf() {
    # Simulate slow writes only for inherited flood diagnostics.
    if [[ $TEST_FLOOD == yes && ${2-} == "inherited flood "* ]]; then command sleep 0.04; fi
    builtin printf "$@"
}
du() { printf 'unexpected filesystem scan\n' >> "$MARK/scans"; echo 2000; }
configure_system() { : > "$MARK/advanced"; echo configured; exit 0; }
cleanup() { stop_packages; }
case $TEST_MODE in
progress) PROGRESS=1 ;;
ui) UI_ON=1 ;;
esac
do_install
'''
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), MARK=str(m),
                       PATH=str(m) + os.pathsep + os.environ["PATH"],
                       TEST_STATUS=str(exit_code), TEST_MODE=mode, TEST_REPO=repo,
                       TEST_SPLIT="yes" if split else "no",
                       TEST_INHERITED="yes" if inherited else "no",
                       TEST_CHATTY="yes" if chatty else "no",
                       TEST_FLOOD="yes" if flood else "no")
            r = subprocess.run(["bash", "-c", harness], env=env, text=True,
                               capture_output=True, timeout=10)
            self.assertEqual(r.returncode, 0 if exit_code == 0 else 1, (r.stdout, r.stderr))
            log = (m / "install.log").read_text()
            args = (m / "args").read_text().splitlines()
            scans = (m / "scans").exists()
            if inherited:
                # The child still has the output pipe open; the installer
                # must advance when its actual worker exits.
                # The harmless child only closes its pipe after observing
                # the next installation step, or timing out independently.
                deadline = time.monotonic() + 6
                while not (m / "events").exists() and time.monotonic() < deadline:
                    time.sleep(0.05)
                self.assertEqual((m / "events").read_text(), "installer advanced\n")
            return r.stdout, log, args, scans

    def test_events_are_monotonic_and_bounded(self):
        records = (
            "not a progress line\n"
            "progress\t0.0\t1\tDownloading\n"
            "progress\t50.0\t0\tInstalling\n"
            "progress\t10.0\t0\tOut of order\n"
            "progress\t100.1\t0\tImpossible percent\n"
            ":: (1/2) installing Untrusted human line\n"
            ":: (2/2) installing Untrusted human line\n"
            "progress\t50.1\t0\tDuplicate displayed percentage\n"
            "progress\t999999999999999999999999\t0\tBad number\n"
            "progress\t68;touch broken\t0\tBad number\n"
            "progress\t80\t0\tInteger used by older output\n"
            "progress\t100.0\t0\tFinishing"
        )
        for mode in ("progress", "ui"):
            with self.subTest(mode=mode):
                out, log, args, scanned = self.install(records, mode=mode)
                self.assertIn("--porcelain", args)
                self.assertFalse(scanned)
                self.assertEqual([int(line.split()[1]) for line in out.splitlines()
                                  if line.startswith("PROGRESS ")], [0, 4, 8, 41, 61, 74, 75])
                self.assertIn("configured", out)
                for line in records.splitlines():
                    self.assertIn(line, log)
                self.assertIn("simulated hook diagnostic", log)

    def test_unknown_output_and_worker_status(self):
        for exit_code in (0, 7):
            with self.subTest(exit_code=exit_code):
                records = "unrecognized output\n"
                if exit_code:
                    records += "progress\t100.0\t0\tFinishing\n"
                out, log, args, scanned = self.install(records, exit_code=exit_code)
                self.assertIn("--porcelain", args)
                self.assertFalse(scanned)
                self.assertIn("unrecognized output", log)
                if exit_code:
                    self.assertIn("ERROR The packages could not be installed", out)
                    self.assertNotIn("configured", out)
                    self.assertNotIn("PROGRESS 75", out)
                else:
                    self.assertIn("PROGRESS 75", out)
                    self.assertIn("configured", out)

    def test_split_line_and_inherited_output_do_not_stall(self):
        out, log, _, scanned = self.install("progress\t99.0\t0\tFinishing\n", split=True, inherited=True)
        self.assertFalse(scanned)
        self.assertIn("PROGRESS 41 Install the packages", out)
        self.assertIn("PROGRESS 74 Install the packages", out)
        self.assertIn("progress\t50.0\t0\tSplit line", log)
        self.assertIn("configured", out)

    def test_chatty_inherited_stdout_does_not_hold_up_package_completion(self):
        out, log, _, scanned = self.install("human diagnostic\n", inherited=True,
                                           chatty=True, repo="")
        self.assertFalse(scanned)
        self.assertIn("configured", out)
        self.assertIn("human diagnostic", log)

    def test_continuous_inherited_output_has_bounded_drain(self):
        out, log, _, scanned = self.install("human diagnostic\n", inherited=True,
                                           flood=True, repo="")
        self.assertFalse(scanned)
        self.assertIn("configured", out)
        self.assertIn("human diagnostic", log)
        self.assertIn("stopped reading inherited package output", log)

    def test_missing_or_unrelated_worker_is_not_success(self):
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB))
        shell = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
for PACKAGES_PID in "" -1 0 2147483647; do
    if follow_packages; then exit 91; fi
    [[ -z $PACKAGES_PID ]] || exit 92
done
'''
        r = subprocess.run(["bash", "-c", shell], env=env, capture_output=True, text=True, timeout=5)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_oversized_diagnostic_is_logged_but_not_parsed(self):
        long_line = "x" * 4096 + "progress\t99.0\t0\tNot a record" + "y" * 5000
        out, log, _, scanned = self.install(long_line + "\nprogress\t50.0\t0\tActual\n")
        self.assertFalse(scanned)
        self.assertNotIn("PROGRESS 74", out)
        self.assertIn("PROGRESS 41", out)
        self.assertEqual(log.count("x" * 4096), 1)
        # Independent stderr writes may interleave with the streamed line.
        for diagnostic in ("simulated hook diagnostic\n",
                           "progress\t99.0\t0\tNot a Quarry event\n",
                           ":: (1/2) installing Not a Quarry count\n",
                           ":: (2/2) installing Not a Quarry count\n"):
            log = log.replace(diagnostic, "")
        self.assertIn(long_line, log)

    def test_network_repos_keep_the_existing_human_progress(self):
        records = (":: (1/4) installing a 1.0\n"
                   "progress\t99.0\t0\tUnexpected machine record\n"
                   ":: (4/4) installing skipped count\n"
                   ":: (2/2) installing different transaction\n"
                   ":: (2/4) installing b 1.0\n"
                   ":: (9999999999/4) installing malformed\n"
                   ":: (1/0) installing invalid\n"
                   ":: (3/4) upgrading c 1.0\n"
                   ":: (1/4) installing out of order\n"
                   ":: (4/4) removing d 1.0\n")
        for repo in ("https://example.invalid/repo", ""):
            with self.subTest(repo=repo):
                out, log, args, scanned = self.install(records, repo=repo)
                self.assertNotIn("--porcelain", args)
                self.assertFalse(scanned)
                self.assertEqual([int(line.split()[1]) for line in out.splitlines()
                                  if line.startswith("PROGRESS ")], [0, 4, 8, 24, 41, 58, 75])
                self.assertIn("configured", out)
                for line in records.splitlines():
                    self.assertIn(line, log)
                self.assertIn("Not a Quarry event", log)

    def test_plain_install_retains_normal_package_log(self):
        out, log, args, scanned = self.install("human package log\n", mode="plain")
        self.assertNotIn("--porcelain", args)
        self.assertFalse(scanned)
        self.assertIn("human package log", log)
        self.assertIn("configured", out)


class InterruptedInstall(unittest.TestCase):
    def test_interrupt_stops_package_job_and_its_child_before_unmounting(self):
        for monitored in (False, True):
            with self.subTest(monitored=monitored), tempfile.TemporaryDirectory() as tmp:
                m = Path(tmp)
                bin_dir = m / "bin"
                bin_dir.mkdir()
                quarry = bin_dir / "quarry"
                quarry.write_text(r'''#!/bin/bash
printf 'started\n' >> "$MARK/events"
trap 'printf "term\n" >> "$MARK/events"; exit 0' TERM
( trap '' TERM; command sleep 0.5; printf 'late\n' >> "$MARK/events" ) &
wait
''')
                quarry.chmod(0o755)
                harness = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
LOG=$MARK/install.log
T=$MARK/target
mkdir -p "$T"
MODE=manual PROFILE=standard BOOT_DISK=none
PROGRESS=$TEST_PROGRESS
REPO=/fixture/repo
prepare_packages() { :; }
validate_layout() { :; }
mountpoint() { return 1; }
mount_manual() { :; }
make_swap() { :; }
mount_kernel() { :; }
progress() { :; }
sleep() { command sleep 0.05; }
do_install
'''
                env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), MARK=str(m),
                           PATH=str(bin_dir) + os.pathsep + os.environ["PATH"],
                           TEST_PROGRESS="1" if monitored else "")
                p = subprocess.Popen(["bash", "-c", harness], env=env, text=True,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                events = m / "events"
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and p.poll() is None:
                    if events.exists() and "started" in events.read_text():
                        break
                    time.sleep(0.02)
                if not (events.exists() and "started" in events.read_text()):
                    out, err = p.communicate(timeout=5)
                    self.fail(f"package job did not start: {out} {err}")
                p.send_signal(signal.SIGTERM)
                out, err = p.communicate(timeout=5)
                self.assertEqual(p.returncode, 1, (out, err))
                self.assertIn("Interrupted.", out + err)
                time.sleep(0.8)
                self.assertNotIn("late", events.read_text())


    def test_second_interrupt_cannot_skip_package_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            m = Path(tmp)
            quarry = m / "quarry"
            quarry.write_text(r'''#!/bin/bash
trap '' TERM INT
printf 'started\n' >> "$MARK/events"
for i in {1..300}; do
    if grep -qx unmount "$MARK/events"; then
        printf 'late\n' >> "$MARK/events"
        exit
    fi
    command sleep 0.01
done
''')
            quarry.chmod(0o755)
            harness = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
LOG=$MARK/install.log
T=$MARK/target
mkdir -p "$T"
MODE=manual PROFILE=standard BOOT_DISK=none
prepare_packages() { :; }
validate_layout() { :; }
mountpoint() { return 1; }
mount_manual() { MOUNTED=1; }
make_swap() { :; }
mount_kernel() { :; }
progress() { :; }
configure_system() { exit 92; }
awk() { printf '%s\n' "$T"; }
umount() { printf 'unmount\n' >> "$MARK/events"; }
sleep() {
    if [[ -z ${PACKAGES_PID-} ]]; then printf 'stopping\n' >> "$MARK/events"; fi
    command sleep 0.1
}
do_install
'''
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), MARK=str(m),
                       PATH=str(m) + os.pathsep + os.environ["PATH"])
            events = m / "events"
            with subprocess.Popen(["bash", "-c", harness], env=env, text=True,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
                for marker, sig in [("started", signal.SIGTERM), ("stopping", signal.SIGINT)]:
                    deadline = time.monotonic() + 5
                    while time.monotonic() < deadline and p.poll() is None:
                        if events.exists() and marker in events.read_text().splitlines():
                            break
                        time.sleep(0.01)
                    self.assertIsNone(p.poll(), f"installer exited before {marker}")
                    self.assertTrue(events.exists() and marker in events.read_text().splitlines(),
                                    f"installer did not reach {marker}")
                    p.send_signal(sig)
                out, err = p.communicate(timeout=5)
                self.assertEqual(p.returncode, 1, (out, err))
            time.sleep(0.3)
            self.assertIn("unmount", events.read_text().splitlines())
            self.assertNotIn("late", events.read_text().splitlines())


    def test_interrupt_during_package_pid_capture_stops_worker(self):
        # Interrupt before the PID assignment, both before setsid and after
        # the actual package command has entered its new process group.
        for before_setsid, monitored in ((False, False), (True, False), (False, True), (True, True)):
            with self.subTest(before_setsid=before_setsid, monitored=monitored), tempfile.TemporaryDirectory() as tmp:
                m = Path(tmp)
                worker = m / ("setsid" if before_setsid else "quarry")
                worker.write_text(r'''#!/bin/bash
trap 'printf "term\n" >> "$MARK/events"; exit' TERM
printf 'ready\n' >> "$MARK/events"
deadline=$((SECONDS + 3))
while ((SECONDS < deadline)); do
    if [[ -e $MARK/unmounted ]]; then
        printf 'late\n' >> "$MARK/events"
        exit
    fi
done
''')
                worker.chmod(0o755)
                harness = r'''
. "$ANDESITE_INSTALL_LIB/andesite-install"
LOG=$MARK/install.log
T=$MARK/target
mkdir -p "$T"
MODE=manual PROFILE=standard BOOT_DISK=none
PROGRESS=$TEST_PROGRESS
REPO=/fixture/repo
prepare_packages() { :; }
validate_layout() { :; }
mountpoint() { return 1; }
mount_manual() { MOUNTED=1; }
make_swap() { :; }
mount_kernel() { :; }
progress() { :; }
configure_system() { exit 92; }
awk() { printf '%s\n' "$T"; }
umount() { : > "$MARK/unmounted"; }
# Synchronize the test at the real assignment without a production hook.
set -T
trap '
    if [[ $BASHPID == $$ && $BASH_COMMAND == "PACKAGES_PID=\$!" ]]; then
        deadline=$((SECONDS + 2))
        while [[ ! -s $MARK/events && $SECONDS -lt $deadline ]]; do command sleep 0.01; done
        [[ -s $MARK/events ]] || exit 93
        kill -TERM "$$"
    fi
' DEBUG
do_install
'''
                env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), MARK=str(m),
                           PATH=str(m) + os.pathsep + os.environ["PATH"],
                           TEST_PROGRESS="1" if monitored else "")
                r = subprocess.run(["bash", "-c", harness], env=env, text=True,
                                   capture_output=True, timeout=8)
                self.assertEqual(r.returncode, 1, (r.stdout, r.stderr))
                self.assertIn("Interrupted.", r.stdout + r.stderr)
                self.assertTrue((m / "unmounted").exists())
                time.sleep(0.2)
                self.assertEqual((m / "events").read_text().splitlines(), ["ready", "term"])


class Validation(unittest.TestCase):
    BASE = r'''
MODE=manual
MOUNTS=/dev/data1:/:ext4
BOOT_DISK=none
USER_NAME=ada
USER_PASSWORD=pw
check_profile() { :; }
# Keep baseline account validation independent of names on the test host.
awk() {
    case "${@: -1}" in
        /etc/passwd) builtin command awk "${@:1:$#-1}" <<< 'root:x:0:0::/:/bin/sh' ;;
        /etc/group) builtin command awk "${@:1:$#-1}" <<< 'root:x:0:' ;;
        *) builtin command awk "$@" ;;
    esac
}
'''

    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory()
        cls.kb_env = keyboard_fixture(cls._tmp.name)

    @classmethod
    def tearDownClass(cls):
        cls._tmp.cleanup()

    def validate(self, extra=""):
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), **self.kb_env)
        r = subprocess.run(["bash", "-c", STUBS + self.BASE + extra + "\nvalidate"],
                           env=env, text=True, capture_output=True, timeout=5)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def test_accepts_valid_answers_and_reports_invalid_values(self):
        self.assertEqual(self.validate(), "")
        cases = (
            ("ENCRYPT=maybe", "ENCRYPT must be yes or no"),
            ("ENCRYPT=yes", "ENCRYPT needs a PASSPHRASE"),
            ("ENCRYPT=yes\nPASSPHRASE=x", "ENCRYPT works only with MODE=disk"),
            ("SWAP=few", "SWAP must be auto or a number of MiB"),
            ("HOSTNAME=bad_host", "not a valid host name"),
            ("HOSTNAME=-bad", "not a valid host name"),
            ("TIMEZONE=No/Such", "unknown time zone No/Such"),
            ("KEYMAP=../x", "bad keymap name ../x"),
            ("PROFILE=server", "PROFILE must be minimal, standard or desktop"),
            ("USER_NAME=Root", "cannot be used as a user name"),
            ("USER_NAME=ada\nUSER_PASSWORD=", "the user ada needs a password"),
            ("USER_NAME=\nUSER_PASSWORD=\nROOT_PASSWORD=\nPROFILE=minimal",
             "set ROOT_PASSWORD or USER_NAME"),
            ("XKB_LAYOUT=US", "bad keyboard layout US"),
            ("XKB_VARIANT=bad.variant", "bad keyboard variant bad.variant"),
            ("LANGUAGE=en_US.utf8", "LANGUAGE must look like de_DE.UTF-8"),
            ("USER_ADMIN=maybe", "USER_ADMIN must be yes or no"),
            ("SSH=maybe", "SSH must be yes or no"),
            ("AUTOLOGIN=maybe", "AUTOLOGIN must be yes or no"),
            ("SCREEN_READER=maybe", "SCREEN_READER must be yes or no"),
            ("COLOR_SCHEME=blue", "COLOR_SCHEME must be dark, light or auto"),
            ("ACCENT=orange", "unknown ACCENT orange"),
            ("DESKTOP_STYLE=panel", "DESKTOP_STYLE must be taskbar or dock"),
            ("ROOT_PASSWORD=\nUSER_ADMIN=no",
             "without a root password the user must be an administrator"),
            ("USER_FULLNAME=Ada:Lovelace", "full name must not have a colon or comma"),
            ("USER_FULLNAME=Ada,Lovelace", "full name must not have a colon or comma"),
            ("FINISH=halt", "FINISH must be reboot, poweroff or nothing"),
        )
        for extra, expected in cases:
            with self.subTest(extra=extra):
                self.assertIn(expected, self.validate(extra))

    def test_text_registry_retains_layout_and_variant_ids(self):
        recipe = LIB.parents[1] / "packages/andesite-installer/recipe.sh"
        with tempfile.TemporaryDirectory() as tmp:
            full = Path(keyboard_fixture(tmp)["ANDESITE_XKB_RULES"])
            def registry():
                return subprocess.run(["bash", "-c", '. "$1"; keyboard_registry "$2"',
                                       "test", str(recipe), str(full)], text=True,
                                      capture_output=True, timeout=5)
            built = registry()
            self.assertEqual(built.returncode, 0, built.stderr)
            self.assertEqual(built.stdout.splitlines(), [
                "! layout", "us", "de", "fr", "gb", "! variant", "intl us:", "dvorak us:",
                "colemak us:", "nodeadkeys de:", "neo de:", "bepo fr:",
            ])
            compact = Path(tmp) / "compact.lst"
            compact.write_text(built.stdout)
            selection = "XKB_RULES_FILE=" + shlex.quote(str(compact)) + "\nXKB_LAYOUT=us,de\n"
            self.assertEqual(self.validate(selection + "XKB_VARIANT=dvorak,neo"), "")
            self.assertIn("bad keyboard variant neo,dvorak", self.validate(selection + "XKB_VARIANT=neo,dvorak"))
            for broken in ("", "! layout\n  us English\n", "! variant\n  intl us: English\n"):
                full.write_text(broken)
                self.assertNotEqual(registry().returncode, 0)

    def test_keyboard_names_against_catalogs(self):
        valid = (
            "KEYMAP=us", "KEYMAP=de", "KEYMAP=neo", "KEYMAP=en-latin9", "KEYMAP=extra",
            "KEYMAP=colemak/en-latin9", "KEYMAP=en-latin9\nKEYMAPS_DIR=/missing",
            "XKB_VARIANT=intl", "KEYMAP=de-latin1\nXKB_VARIANT=neo",
            "XKB_LAYOUT=us", "XKB_LAYOUT=de", "XKB_LAYOUT=us,de",
            "XKB_LAYOUT=de\nXKB_VARIANT=neo",
            "XKB_LAYOUT=us,de\nXKB_VARIANT=dvorak,neo",
            "XKB_LAYOUT=de,us\nXKB_VARIANT=neo,",
            "XKB_LAYOUT=us,de\nXKB_VARIANT=,neo",
        )
        for extra in valid:
            with self.subTest(valid=extra):
                self.assertEqual(self.validate(extra), "")

        invalid = (
            ("KEYMAP=not-a-keymap", "bad keymap name not-a-keymap"),
            ("KEYMAP=hidden", "bad keymap name hidden"),
            ("KEYMAP=mistyped/us", "bad keymap name mistyped/us"),
            ("XKB_LAYOUT=us\nXKB_VARIANT=,neo", "bad keyboard variant ,neo"),
            ("XKB_VARIANT=neo", "bad keyboard variant neo"),
            ("KEYMAP=de-latin1\nXKB_VARIANT=intl", "bad keyboard variant intl"),
            ("XKB_LAYOUT=zz", "bad keyboard layout zz"),
            ("XKB_LAYOUT=us,zz", "bad keyboard layout us,zz"),
            ("XKB_VARIANT=badvariant", "bad keyboard variant badvariant"),
            ("XKB_LAYOUT=us\nXKB_VARIANT=badvariant", "bad keyboard variant badvariant"),
            ("XKB_LAYOUT=us\nXKB_VARIANT=neo", "bad keyboard variant neo"),
            ("XKB_LAYOUT=us,de\nXKB_VARIANT=dvorak,badvariant",
             "bad keyboard variant dvorak,badvariant"),
        )
        for extra, expected in invalid:
            with self.subTest(invalid=extra):
                self.assertIn(expected, self.validate(extra))


class Configuration(unittest.TestCase):
    def run_target(self, setup, commands, returncode=0):
        with tempfile.TemporaryDirectory() as target:
            t = Path(target)
            setup(t)
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(LIB), ANDESITE_TARGET=target)
            # Ignore the host's live network state; do not copy host credentials.
            isolated = r"""
cp() {
    case "$*" in
        *"/etc/dhcpcd.conf"*|*"/etc/resolv.conf.head"*) return 0 ;;
        *"/var/lib/iwd/"*) echo "Unexpected live Wi-Fi copy" >&2; return 91 ;;
        *) echo "Unexpected copy from live system" >&2; return 91 ;;
    esac
}
compgen() {
    if [[ $* == *'/var/lib/iwd/'* ]]; then return 1; fi
    builtin compgen "$@"
}
"""
            r = subprocess.run(["bash", "-c", STUBS + isolated + commands], env=env,
                               text=True, capture_output=True, timeout=5)
            files = {}
            for p in t.rglob("*"):
                rel = str(p.relative_to(t))
                if p.is_symlink():
                    files[rel] = "-> " + os.readlink(p)
                elif p.is_file():
                    files[rel] = p.read_text()
            self.assertEqual(r.returncode, returncode, r.stderr + r.stdout)
            return r, files

    @staticmethod
    def setup_config(t):
        (t / "etc/andesite").mkdir(parents=True)
        (t / "etc/fstab").write_text("# keep me\n")
        (t / "etc/hosts").write_text("127.0.0.1 localhost\n127.0.1.1 old oldhost\n")
        (t / "etc/vconsole.conf").write_text("KEYMAP=old\nFONT=lat0-16\nXKBLAYOUT=old\nXKBVARIANT=old\n")
        (t / "etc/locale.conf").write_text("LANG=C.UTF-8\n")
        (t / "etc/group").write_text("root:x:0:\nwheel:x:10:\nadm:x:4:\nvideo:x:44:\naudio:x:29:\n")

    @staticmethod
    def setup_boot(t):
        (t / "etc/default").mkdir(parents=True)
        (t / "etc/andesite").mkdir(parents=True)
        (t / "etc/mkinitramfs.conf").write_text("CRYPTSETUP=auto\nMODULES=generic\n")
        (t / "etc/default/grub").write_text(
            'GRUB_TIMEOUT=4\nGRUB_CMDLINE_LINUX=""\nGRUB_CMDLINE_LINUX_DEFAULT="quiet splash"\n'
            '#GRUB_TERMINAL="console serial"\n#GRUB_SERIAL_COMMAND="serial --unit=0 --speed=115200"\n')

    def test_configure_system_writes_core_and_desktop_settings(self):
        r, files = self.run_target(self.setup_config, r'''
PROFILE=desktop
FSTAB="UUID=root / ext4 rw,relatime 0 1"$'\n'
HOSTNAME=host.example.org
TIMEZONE=Europe/Istanbul
KEYMAP=us
XKB_LAYOUT=de
XKB_VARIANT=neo
LANGUAGE=de_DE.UTF-8
ROOT_PASSWORD=rootpw
USER_NAME=ada
USER_FULLNAME=Ada
USER_PASSWORD=secret
USER_ADMIN=yes
SSH=yes
AUTOLOGIN=yes
COLOR_SCHEME=light
ACCENT=teal
DESKTOP_STYLE=dock
SCREEN_READER=no
T=$ANDESITE_TARGET
in_target() { echo "CHROOT $*"; }
set_password() { echo "PASS $*"; }
configure_system
''')
        self.assertEqual(files["etc/hostname"], "host.example.org\n")
        self.assertTrue(files["etc/fstab"].startswith("# keep me\n"))
        self.assertIn("UUID=root", files["etc/fstab"])
        self.assertIn("rw,relatime", files["etc/fstab"])
        self.assertIn("127.0.0.1 localhost", files["etc/hosts"])
        self.assertNotIn("oldhost", files["etc/hosts"])
        self.assertIn("127.0.1.1\thost.example.org host\n", files["etc/hosts"])
        self.assertEqual(files["etc/localtime"], "-> ../usr/share/zoneinfo/Europe/Istanbul")
        for line in ("KEYMAP=us\n", "FONT=lat0-16\n", "XKBLAYOUT=de\n", "XKBVARIANT=neo\n"):
            self.assertIn(line, files["etc/vconsole.conf"])
        self.assertEqual(files["etc/locale.conf"], "LANG=de_DE.UTF-8\n")
        self.assertEqual(files["etc/andesite/autologin"], "ada\n")
        self.assertEqual(files["home/ada/.config/glib-2.0/settings/keyfile"],
                         "[org/andesite/desktop]\ncolor-scheme='light'\naccent='teal'\n"
                         "desktop-style='dock'\nsetup-done=true\n")
        self.assertIn("PASS root rootpw", r.stdout)
        self.assertIn("CHROOT useradd -m -s /bin/bash -c Ada -G wheel,adm,video,audio ada", r.stdout)
        self.assertIn("PASS ada secret", r.stdout)
        self.assertIn("CHROOT service enable sshd", r.stdout)
        self.assertIn("CHROOT chown -R ada: /home/ada/.config", r.stdout)

    def test_configure_system_maps_keymap_and_handles_nonadmin_user(self):
        r, files = self.run_target(self.setup_config, r'''
PROFILE=standard
FSTAB="UUID=root / ext4 rw,relatime 0 1"$'\n'
HOSTNAME=andesite
TIMEZONE=UTC
KEYMAP=de-latin1
XKB_LAYOUT=
XKB_VARIANT=neo
LANGUAGE=
ROOT_PASSWORD=rootpw
USER_NAME=bob
USER_FULLNAME=Bob
USER_PASSWORD=secret
USER_ADMIN=no
SSH=no
T=$ANDESITE_TARGET
KEYBOARDS_FILE=$T/keyboards
printf 'German\tde\t\tde-latin1\nGerman (Neo)\tde\tneo\tneo\n' > "$KEYBOARDS_FILE"
# The non-default inferred variant is kept only when none was supplied.
KEYMAP=neo XKB_VARIANT= resolve_xkb
[[ $RESOLVED_XKB_LAYOUT == de && $RESOLVED_XKB_VARIANT == neo ]] || exit 1
KEYMAP=de-latin1 XKB_VARIANT= resolve_xkb
[[ $RESOLVED_XKB_LAYOUT == de && -z $RESOLVED_XKB_VARIANT ]] || exit 1
in_target() { echo "CHROOT $*"; }
set_password() { echo "PASS $*"; }
configure_system
''')
        for line in ("KEYMAP=de-latin1\n", "FONT=lat0-16\n", "XKBLAYOUT=de\n", "XKBVARIANT=neo\n"):
            self.assertIn(line, files["etc/vconsole.conf"])
        self.assertEqual(files["etc/locale.conf"], "LANG=C.UTF-8\n")
        self.assertEqual(files["etc/hosts"],
                         "127.0.0.1 localhost\n127.0.1.1\tandesite\n")
        self.assertIn("PASS root rootpw", r.stdout)
        self.assertIn("CHROOT useradd -m -s /bin/bash -c Bob -G video,audio bob", r.stdout)
        self.assertIn("PASS bob secret", r.stdout)
        self.assertNotIn("service enable sshd", r.stdout)
        self.assertNotIn("etc/andesite/autologin", files)
        self.assertFalse(any(name.startswith("home/bob") for name in files))

    def boot_result(self, uefi, boot_disk, mountpoint="return 1",
                    in_target='echo "CHROOT $*"', returncode=0):
        commands = f'''
T=$ANDESITE_TARGET
KERNEL_OPTIONS=
CRYPT_DEV=
BOOT_DISK={boot_disk}
uefi() {{ return {uefi}; }}
in_target() {{
{in_target}
}}
mountpoint() {{
{mountpoint}
}}
install_boot
'''
        return self.run_target(self.setup_boot, commands, returncode=returncode)

    def test_install_boot_encrypted_rebuilds_initramfs_and_uefi_entry(self):
        r, files = self.run_target(self.setup_boot, r'''
T=$ANDESITE_TARGET
KERNEL_OPTIONS="console=ttyS0,115200 ro"
CRYPT_DEV=/dev/data4
BOOT_DISK=/dev/data
uefi() { return 0; }
in_target() { echo "CHROOT $*"; }
mountpoint() { [[ $2 == "$T/boot/efi" ]]; }
install_boot
''')
        self.assertEqual(files["etc/mkinitramfs.conf"], "CRYPTSETUP=yes\nMODULES=generic\n")
        grub = files["etc/default/grub"]
        self.assertIn("GRUB_CMDLINE_LINUX='cryptdevice=UUID=id-data4:cryptroot console=ttyS0,115200 ro'", grub)
        self.assertIn('GRUB_TERMINAL="console serial"', grub)
        self.assertIn('GRUB_SERIAL_COMMAND="serial --unit=0 --speed=115200"', grub)
        self.assertNotIn("#GRUB_TERMINAL", grub)
        self.assertNotIn("etc/andesite/no-kernel-hook", files)
        calls = [
            "CHROOT /usr/lib/andesite/kernel-hook",
            "CHROOT grub-install --target=i386-pc /dev/data",
            "CHROOT grub-install --target=x86_64-efi --efi-directory=/boot/efi --removable --no-nvram",
            "CHROOT grub-install --target=x86_64-efi --efi-directory=/boot/efi --bootloader-id=andesite",
            "CHROOT grub-mkconfig -o /boot/grub/grub.cfg",
        ]
        positions = [r.stdout.index(call) for call in calls]
        self.assertEqual(positions, sorted(positions))

    def test_install_boot_failures_and_uefi_fallback(self):
        r, _ = self.boot_result(1, "/dev/data", mountpoint="return 1",
                                in_target='echo "CHROOT $*"; [[ "$*" != *"grub-install --target=i386-pc"* ]]',
                                returncode=1)
        self.assertIn("BIOS boot loader could not be installed on /dev/data.", r.stderr)
        self.assertIn("CHROOT grub-install --target=i386-pc /dev/data", r.stdout)
        self.assertNotIn("x86_64-efi", r.stdout)
        self.assertNotIn("grub-mkconfig", r.stdout)

        r, files = self.boot_result(0, "/dev/data", mountpoint='[[ $2 == "$T/efi" ]]',
                                    in_target='echo "CHROOT $*"; case "$*" in '
                                              '*"grub-install --target=i386-pc"*|*"--bootloader-id=andesite"*) return 1 ;; esac')
        log = files["andesite-install-test.log"]
        self.assertIn("going on without the BIOS boot loader", log)
        self.assertIn("no boot entry in the firmware; it will use the fallback path", log)
        self.assertIn("CHROOT grub-install --target=x86_64-efi --efi-directory=/efi --removable --no-nvram", r.stdout)
        self.assertIn("CHROOT grub-install --target=x86_64-efi --efi-directory=/efi --bootloader-id=andesite", r.stdout)
        self.assertIn("CHROOT grub-mkconfig -o /boot/grub/grub.cfg", r.stdout)

        r, _ = self.boot_result(0, "none", mountpoint="return 1", returncode=1)
        self.assertIn("There is no EFI system partition to boot from.", r.stderr)
        self.assertNotIn("x86_64-efi", r.stdout)
        self.assertNotIn("grub-mkconfig", r.stdout)

        r, _ = self.boot_result(0, "none", mountpoint='[[ $2 == "$T/boot/efi" ]]',
                                in_target='echo "CHROOT $*"; [[ "$*" != *"--removable"* ]]',
                                returncode=1)
        self.assertIn("The UEFI boot loader could not be installed.", r.stderr)
        self.assertIn("--removable --no-nvram", r.stdout)
        self.assertNotIn("grub-mkconfig", r.stdout)


if __name__ == "__main__":
    unittest.main()
