#!/usr/bin/env python3
"""Stage and check the base system files: accounts, layout, identity and keyboards."""
import os
import re
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
BASE = TOP / "packages/andesite-base"
FILES = BASE / "files"
EVDEV_LST = Path("/usr/share/X11/xkb/rules/evdev.lst")
EXPECTED_CONFFILES = {
    "/etc/fstab", "/etc/group", "/etc/gshadow", "/etc/hostname", "/etc/hosts",
    "/etc/issue", "/etc/locale.conf", "/etc/motd", "/etc/passwd", "/etc/profile",
    "/etc/shadow", "/etc/shells", "/etc/skel/.bash_profile", "/etc/skel/.bashrc",
    "/etc/vconsole.conf",
}
SYMLINKS = {
    "/bin": "usr/bin",
    "/sbin": "usr/bin",
    "/lib": "usr/lib",
    "/lib64": "usr/lib",
    "/usr/sbin": "bin",
    "/usr/lib64": "lib",
    "/var/run": "../run",
    "/var/lock": "../run/lock",
    "/etc/mtab": "../proc/self/mounts",
    "/etc/os-release": "../usr/lib/os-release",
}


def distro_conf():
    conf = {}
    for line in (TOP / "distro.conf").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        conf[key.strip()] = value
    return conf


class BaseSystemFiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch = tempfile.TemporaryDirectory(prefix="andesite-base.")
        cls.root = Path(cls.scratch.name) / "root"
        cls.src = Path(cls.scratch.name) / "src"
        cls.root.mkdir()
        cls.src.mkdir()
        cls.conf = distro_conf()
        script = (
            'set -eu; '
            '. "$1"; '
            'RECIPE=$2 PKG=$3 SRC=$4; '
            '. "$2/recipe.sh"; '
            'package; '
            'printf "%s\\n" "${conffiles[@]}"'
        )
        result = subprocess.run(
            ["bash", "-ec", script, "base", str(TOP / "distro.conf"), str(BASE),
             str(cls.root), str(cls.src)],
            text=True, capture_output=True, timeout=30,
        )
        if result.returncode != 0:
            raise AssertionError("andesite-base package() failed:\n" + result.stderr)
        cls.conffiles = result.stdout.splitlines()
        cls.recipe = (BASE / "recipe.sh").read_text(encoding="utf-8")

    @classmethod
    def tearDownClass(cls):
        cls.scratch.cleanup()

    def path(self, absolute):
        return self.root / absolute.lstrip("/")

    def mode(self, absolute):
        return stat.S_IMODE(self.path(absolute).lstat().st_mode)

    def test_account_databases_are_consistent(self):
        def records(name, fields):
            rows = []
            seen = set()
            for line in self.path("/etc/" + name).read_text(encoding="utf-8").splitlines():
                if not line:
                    continue
                parts = line.split(":")
                self.assertEqual(len(parts), fields, f"{name}: malformed line {line!r}")
                self.assertTrue(parts[0] and parts[0] not in seen,
                                f"{name}: empty or duplicate name {parts[0]!r}")
                seen.add(parts[0])
                rows.append(parts)
            self.assertTrue(rows, f"{name} is empty")
            return rows

        passwd = records("passwd", 7)
        group = records("group", 4)
        shadow = records("shadow", 9)
        gshadow = records("gshadow", 4)

        self.assertEqual({r[0] for r in shadow}, {r[0] for r in passwd})
        self.assertEqual({r[0] for r in gshadow}, {r[0] for r in group})
        user_ids = [int(r[2]) for r in passwd]
        group_ids = [int(r[2]) for r in group]
        self.assertEqual(len(set(user_ids)), len(user_ids), "duplicate UID in passwd")
        self.assertEqual(len(set(group_ids)), len(group_ids), "duplicate GID in group")
        by_user = {r[0]: r for r in passwd}
        by_group = {r[0]: r for r in group}
        by_shadow = {r[0]: r for r in shadow}
        by_gshadow = {r[0]: r for r in gshadow}
        for name, user in by_user.items():
            self.assertIn(int(user[3]), group_ids, f"{name}: primary GID {user[3]} missing from group")
            password = by_shadow[name][1]
            self.assertTrue(password.startswith(("!", "*")),
                            f"{name}: base account password must be locked, got {password!r}")
        for name, members in by_group.items():
            self.assertEqual(by_gshadow[name][2], "", f"{name}: gshadow has unexpected administrators")
            self.assertEqual(by_gshadow[name][3], members[3],
                             f"{name}: gshadow members differ from group members")
            for member in filter(None, members[3].split(",")):
                self.assertIn(member, by_user, f"{name}: unknown member {member}")

        self.assertEqual(by_user["root"][2:4], ["0", "0"])
        self.assertEqual(by_user["root"][6], "/bin/bash")
        self.assertEqual(by_user["nobody"][2:4], ["65534", "65534"])
        for name, user in by_user.items():
            if name != "root":
                self.assertEqual(user[6], "/usr/bin/nologin",
                                 f"{name}: system account needs the nologin shell")

        shells = self.path("/etc/shells").read_text(encoding="utf-8").splitlines()
        self.assertEqual(shells, ["/bin/sh", "/bin/bash", "/usr/bin/sh", "/usr/bin/bash"])
        bash_recipe = (TOP / "packages/bash/recipe.sh").read_text(encoding="utf-8")
        self.assertIn('ln -s bash "$PKG/usr/bin/sh"', bash_recipe)
        self.assertIn("provides=(sh)", bash_recipe)

    def test_installed_layout_conffiles_and_identity(self):
        self.assertLessEqual(EXPECTED_CONFFILES, set(self.conffiles),
                             f"recipe conffiles missing {sorted(EXPECTED_CONFFILES - set(self.conffiles))}")
        for item in self.conffiles:
            path = self.path(item)
            self.assertTrue(path.is_file() and not path.is_symlink(),
                            f"conffile {item} is not an installed regular file")
        for item in EXPECTED_CONFFILES:
            expected = 0o600 if item in ("/etc/shadow", "/etc/gshadow") else 0o644
            self.assertEqual(self.mode(item), expected, f"wrong mode for {item}")

        for link, target in SYMLINKS.items():
            path = self.path(link)
            self.assertTrue(path.is_symlink(), f"{link} is not a symlink")
            self.assertEqual(os.readlink(path), target, f"{link} points elsewhere")

        for directory, mode in (("/root", 0o750), ("/tmp", 0o1777), ("/var/tmp", 0o1777)):
            self.assertEqual(self.mode(directory), mode, f"wrong mode for {directory}")
        for directory in ("/etc/profile.d", "/etc/sysctl.d", "/etc/modprobe.d",
                          "/etc/modules-load.d", "/etc/tmpfiles.d",
                          "/etc/dinit.d/boot.d", "/etc/dinit.d/login.d",
                          "/etc/dinit.d/network.d", "/usr/share/andesite"):
            self.assertTrue(self.path(directory).is_dir(), f"missing directory {directory}")

        for helper in ("/usr/lib/andesite/sysuser", "/usr/bin/service"):
            path = self.path(helper)
            self.assertEqual(self.mode(helper), 0o755, f"{helper} is not executable")
            self.assertTrue(path.read_text(encoding="utf-8").startswith("#!/bin/sh\n"))
            self.assertEqual(path.read_bytes(), (FILES / Path(helper).name).read_bytes())

        for installed, source, mode in (
            ("/etc/passwd", "passwd", 0o644), ("/etc/group", "group", 0o644),
            ("/etc/shadow", "shadow", 0o600), ("/etc/gshadow", "gshadow", 0o600),
            ("/etc/fstab", "fstab", 0o644), ("/etc/hostname", "hostname", 0o644),
            ("/etc/hosts", "hosts", 0o644), ("/etc/shells", "shells", 0o644),
            ("/etc/profile", "profile", 0o644), ("/etc/locale.conf", "locale.conf", 0o644),
            ("/etc/vconsole.conf", "vconsole.conf", 0o644),
            ("/etc/skel/.bashrc", "skel.bashrc", 0o644),
            ("/etc/skel/.bash_profile", "skel.bash_profile", 0o644),
            ("/usr/lib/sysctl.d/50-andesite.conf", "sysctl-hardening.conf", 0o644),
            ("/usr/lib/modprobe.d/50-andesite.conf", "modprobe-blacklist.conf", 0o644),
            ("/usr/share/andesite/keyboards", "keyboards", 0o644),
        ):
            path = self.path(installed)
            self.assertTrue(path.is_file(), f"{installed} is missing")
            self.assertEqual(self.mode(installed), mode, f"wrong mode for {installed}")
            self.assertEqual(path.read_bytes(), (FILES / source).read_bytes(),
                             f"{installed} differs from packages/andesite-base/files/{source}")

        os_release = {}
        for line in self.path("/usr/lib/os-release").read_text(encoding="utf-8").splitlines():
            key, separator, value = line.partition("=")
            self.assertTrue(separator, f"malformed os-release line {line!r}")
            if len(value) >= 2 and value[0] == value[-1] == '"':
                value = value[1:-1]
            os_release[key] = value
        url = re.search(r'^url="([^"]+)"$', self.recipe, re.M).group(1)
        name, version, codename = (self.conf["DISTRO_NAME"], self.conf["DISTRO_VERSION"],
                                   self.conf["DISTRO_CODENAME"])
        expected_release = {
            "NAME": name,
            "PRETTY_NAME": f"{name} {version} ({codename})",
            "ID": self.conf["DISTRO_ID"],
            "VERSION": f"{version} ({codename})",
            "VERSION_ID": version,
            "VERSION_CODENAME": codename.lower(),
            "ANSI_COLOR": "1;36",
            "HOME_URL": url,
            "BUG_REPORT_URL": url + "/issues",
            "LOGO": self.conf["DISTRO_ID"],
        }
        for key, value in expected_release.items():
            self.assertEqual(os_release.get(key), value, f"os-release {key}")

        for template_name, installed in (("issue", "/etc/issue"), ("motd", "/etc/motd")):
            template = (FILES / template_name).read_text(encoding="utf-8")
            expected = (template.replace("@NAME@", name)
                        .replace("@VERSION@", version).replace("@CODENAME@", codename))
            self.assertEqual(self.path(installed).read_text(encoding="utf-8"), expected)
            self.assertNotIn("@", self.path(installed).read_text(encoding="utf-8"))

        self.assertEqual(self.path("/etc/hostname").read_text(encoding="utf-8"),
                         self.conf["DISTRO_ID"] + "\n")
        hosts = self.path("/etc/hosts").read_text(encoding="utf-8")
        for address in ("127.0.0.1", "::1", "ff02::1", "ff02::2"):
            self.assertRegex(hosts, rf"(?m)^{re.escape(address)}\s+\S+")

        blacklist = []
        for line in self.path("/usr/lib/modprobe.d/50-andesite.conf").read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            self.assertRegex(line, r"^blacklist [A-Za-z0-9_]+$")
            blacklist.append(line.split()[1])
        self.assertTrue(blacklist, "modprobe blacklist has no entries")
        self.assertEqual(len(blacklist), len(set(blacklist)), "duplicate modprobe blacklist entry")
        for module in ("dccp", "sctp", "rds", "tipc", "pcspkr"):
            self.assertIn(module, blacklist)

    def test_keyboard_catalog_format_and_installed_copy(self):
        source = FILES / "keyboards"
        installed = self.path("/usr/share/andesite/keyboards")
        self.assertEqual(installed.read_bytes(), source.read_bytes())
        rows = []
        for lineno, line in enumerate(installed.read_text(encoding="utf-8").splitlines(), 1):
            if not line or line.startswith("#"):
                continue
            fields = line.split("\t")
            self.assertEqual(len(fields), 4, f"keyboards:{lineno}: expected four tab-separated fields")
            title, layout, variant, keymap = fields
            self.assertTrue(title and title == title.strip(), f"keyboards:{lineno}: bad title")
            self.assertRegex(layout, r"^[a-z]{2,8}(,[a-z]{2,8}){0,3}$", f"keyboards:{lineno}: bad layout")
            if variant:
                self.assertRegex(variant, r"^[a-z0-9_-]+$", f"keyboards:{lineno}: bad variant")
            self.assertRegex(keymap, r"^[A-Za-z0-9_][A-Za-z0-9_.-]*(/[A-Za-z0-9_][A-Za-z0-9_.-]*)*$",
                             f"keyboards:{lineno}: bad console keymap")
            rows.append((title, layout, variant, keymap))
        self.assertTrue(rows, "keyboard catalog is empty")
        self.assertEqual(len({r[0] for r in rows}), len(rows), "duplicate keyboard title")
        self.assertEqual(len({(r[1], r[2]) for r in rows}), len(rows), "duplicate layout and variant")
        self.assertIn(("English (US)", "us", "", "us"), rows)

    def test_keyboard_catalog_matches_host_xkb_rules(self):
        if not EVDEV_LST.is_file():
            self.skipTest("no /usr/share/X11/xkb/rules/evdev.lst")
        layouts = set()
        variants = {}
        section = None
        for line in EVDEV_LST.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("!"):
                section = line[1:].strip()
                continue
            if not line.strip():
                continue
            if section == "layout":
                layouts.add(line.split()[0])
            elif section == "variant":
                match = re.match(r"\s*(\S+)\s+([^:]+):", line)
                if match:
                    variant, layout_list = match.groups()
                    for layout in layout_list.split(","):
                        variants.setdefault(layout.strip(), set()).add(variant)
        if not layouts or not variants:
            self.skipTest("evdev.lst has no layout or variant section")
        for lineno, line in enumerate((FILES / "keyboards").read_text(encoding="utf-8").splitlines(), 1):
            if not line or line.startswith("#"):
                continue
            _title, layout, variant, _keymap = line.split("\t")
            self.assertIn(layout, layouts, f"keyboards:{lineno}: XKB layout {layout!r} not in evdev.lst")
            if variant:
                self.assertIn(variant, variants.get(layout, set()),
                              f"keyboards:{lineno}: XKB variant {layout}({variant}) not in evdev.lst")
        vconsole = (FILES / "vconsole.conf").read_text(encoding="utf-8")
        self.assertRegex(vconsole, r"(?m)^XKBLAYOUT=us$")
        self.assertRegex(vconsole, r"(?m)^XKBVARIANT=$")


if __name__ == "__main__":
    unittest.main()
