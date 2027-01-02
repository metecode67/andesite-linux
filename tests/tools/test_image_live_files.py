#!/usr/bin/env python3
"""The live image's service, repository and motd metadata match the image layout."""
from pathlib import Path
import posixpath
import re
import stat
import unittest

TOP = Path(__file__).resolve().parents[2]
LIVE = TOP / "image/live"
SERVICE = LIVE / "usr/lib/dinit.d/live-setup"
REPO = LIVE / "etc/quarry.d/0-medium.repo"
MOTD = LIVE / "etc/motd"
BUILD = TOP / "image/build"
INIT = TOP / "packages/andesite-initramfs/init"
INIT_SERVICES = TOP / "packages/andesite-init/services"
GREETER_SERVICE = TOP / "src/shell/greeter/greeter.service"


def method_source(path, name):
    lines = path.read_text().splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith(f"    def {name}(self"))
    end = next((i for i in range(start + 1, len(lines))
                if lines[i].startswith("    def ") or lines[i].startswith("def ")), len(lines))
    return "\n".join(lines[start:end])


def parse_service(text):
    fields = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        match = re.fullmatch(r"([A-Za-z0-9_-]+)\s*[:=]\s*(.*?)\s*", line)
        if not match:
            raise AssertionError(f"not a service setting: {line!r}")
        fields.setdefault(match.group(1), []).append(match.group(2))
    return fields


class ImageLiveFiles(unittest.TestCase):
    def test_live_setup_service_is_ordered_and_executable(self):
        text = SERVICE.read_text()
        service = parse_service(text)
        self.assertEqual(service.get("description"), ["Live session"])
        self.assertEqual(service.get("type"), ["scripted"])
        self.assertEqual(service.get("command"), ["/usr/lib/andesite/boot/live-setup"])
        self.assertEqual(service.get("depends-on"), ["sysinit"])
        self.assertEqual(service.get("before"),
                         ["login", "greeter", "getty@tty1", "serial-getty"])
        self.assertEqual(service.get("log-type"), ["buffer"])
        self.assertEqual(service.get("restart"), ["false"])
        self.assertIn("# part of the boot sequence", text)

        # Git tracks the executable bit. Test installed modes in tests/image.
        self.assertFalse(SERVICE.stat().st_mode & stat.S_IXUSR)
        command = LIVE / service["command"][0].lstrip("/")
        self.assertTrue(command.is_file(), msg=f"missing service command {command}")
        self.assertTrue(command.stat().st_mode & stat.S_IXUSR)
        self.assertTrue(command.read_text().startswith("#!/bin/sh\n"))

        for target in service["depends-on"] + service["before"]:
            base = target.split("@", 1)[0]
            path = GREETER_SERVICE if base == "greeter" else INIT_SERVICES / base
            self.assertTrue(path.is_file(), msg=f"live-setup refers to unknown service {target}")

        make_live = method_source(BUILD, "make_live")
        self.assertIn('sh("cp", "-a", "--no-preserve=ownership", f"{HERE}/live/.", r)', make_live)
        self.assertIn('self.chroot("service", "enable", "live-setup")', make_live)

    def test_medium_repository_matches_image_and_initramfs_paths(self):
        match = re.search(r"(?m)^\s*base=(/[^\s]+)\s*$", INIT.read_text())
        self.assertIsNotNone(match, "live medium base path not found in initramfs init")
        base = match.group(1)
        init_text = INIT.read_text()
        self.assertIn("$base/medium", init_text)
        self.assertRegex(init_text, r'mount -o ro "\$dev" \$base/medium\b')

        make_repo = method_source(BUILD, "make_repo")
        repo_match = re.search(r'self\.iso\s*/\s*"([^"]+)"', make_repo)
        self.assertIsNotNone(repo_match, "repository path not found in image/build make_repo")
        repo_rel = repo_match.group(1)
        self.assertIn(f"$base/medium/{repo_rel.split('/', 1)[0]}/rootfs.sfs", init_text)

        medium = f"{base}/medium"
        expected_url = "file://" + posixpath.join(medium, repo_rel)
        values = {}
        for line in REPO.read_text().splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            key, separator, value = line.partition("=")
            self.assertTrue(separator, msg=f"not a repository setting: {line!r}")
            values[key.strip()] = value.strip()
        self.assertEqual(values.get("url"), expected_url)
        self.assertFalse(REPO.stat().st_mode & stat.S_IXUSR)

        make_live = method_source(BUILD, "make_live")
        self.assertIn('sh("cp", "-a", "--no-preserve=ownership", f"{HERE}/live/.", r)', make_live)

    def test_motd_commands_and_optional_iwctl(self):
        text = MOTD.read_text()
        commands = []
        for line in text.splitlines():
            match = re.match(r"^    ([a-z][a-z0-9-]*)(?:\s+<[^>]+>)?\s{2,}\S", line)
            if match:
                commands.append(match.group(1))
        self.assertEqual(commands, ["andesite-install", "iwctl", "doas"])
        self.assertFalse(MOTD.stat().st_mode & stat.S_IXUSR)

        installer = (TOP / "packages/andesite-installer/recipe.sh").read_text()
        self.assertIn("$PKG/usr/bin/andesite-install", installer)
        doas = (TOP / "packages/doas/recipe.sh").read_text()
        self.assertIn("$PKG/usr/bin/doas", doas)
        self.assertIn("doas", (TOP / "packages/base/recipe.sh").read_text())

        make_live = method_source(BUILD, "make_live")
        self.assertRegex(make_live, r'if not \(r / "usr/bin/iwctl"\)\.exists\(\):')
        self.assertIn('if "iwctl" not in x', make_live)
        stripped = "".join(x for x in text.splitlines(True) if "iwctl" not in x)
        self.assertNotIn("iwctl", stripped)
        self.assertEqual([re.match(r"^    (\S+)", line).group(1)
                          for line in stripped.splitlines() if line.startswith("    ")],
                         ["andesite-install", "doas"])


if __name__ == "__main__":
    unittest.main()
