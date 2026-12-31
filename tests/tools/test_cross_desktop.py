import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
from exports import Exports, entry, wrapper
from launch import command, environment, store_for, x11_only


class DesktopTest(unittest.TestCase):
    def setUp(self):
        home = tempfile.TemporaryDirectory()
        self.addCleanup(home.cleanup)
        self.home = Path(home.name)
        env = patch.dict(os.environ, HOME=home.name, XDG_DATA_HOME=str(self.home / "data"))
        env.start()
        self.addCleanup(env.stop)
        self.links = Exports("debian")
        self.store = store_for("debian")
        self.cmd = self.home / ".local/bin/debian-sample"
        self.desktop = self.home / "data/applications/org.andesite.Cross.debian.sample.desktop"

    def install(self, root, old):
        paths = ["usr/bin/sample", "usr/share/applications/sample.desktop"]
        for path in paths:
            (root / path).parent.mkdir(parents=True)
        (root / paths[0]).write_text("#!/bin/sh\nexit 0\n")
        (root / paths[0]).chmod(0o755)
        (root / paths[1]).write_text("[Desktop Entry]\nType=Application\nName=Sample\n"
                                    "Exec=/usr/bin/sample --flag %U\nDBusActivatable=true\n")
        state = {"requests": {"sample": ["sample"]}, "packages": {"sample": {"files": paths}}}
        self.links.prepare(root, old, state)
        return state

    def remove(self, root, old):
        self.links.prepare(root, old, {})
        return {}

    def test_install_and_remove(self):
        self.store.change(self.install, self.links.publish)
        self.assertIn('debian sample "$@"', self.cmd.read_text())
        self.assertIn("debian sample --flag %U", self.desktop.read_text())
        self.assertNotIn("DBusActivatable", self.desktop.read_text())
        self.store.change(self.remove, self.links.publish)
        self.assertFalse(os.path.lexists(self.desktop))
        self.assertFalse(os.path.lexists(self.cmd))
        self.assertFalse(self.store.path.exists())

    def test_existing_and_replaced_files(self):
        self.cmd.parent.mkdir(parents=True)
        self.cmd.write_text("keep")
        with self.assertRaises(ValueError):
            self.store.change(self.install, self.links.publish)
        self.assertEqual(self.cmd.read_text(), "keep")
        self.cmd.unlink()
        self.store.change(self.install, self.links.publish)
        self.cmd.unlink()
        self.cmd.write_text("changed")
        self.store.change(self.remove, self.links.publish)
        self.assertEqual(self.cmd.read_text(), "changed")

    def test_metapackage_exports_only_its_command_from_its_dependencies(self):
        def install(root, old):
            names = ["usr/bin/sample", "usr/bin/helper"]
            (root / "usr/bin").mkdir(parents=True)
            for path in names:
                (root / path).write_text("#!/bin/sh\n")
                (root / path).chmod(0o755)
            state = {"requests": {"sample": ["sample", "common"], "helper": ["helper"]},
                     "packages": {"sample": {"files": []}, "helper": {"files": []},
                                  "common": {"files": names}}}
            self.links.prepare(root, old, state)
            return state

        self.store.change(install, self.links.publish)
        self.assertTrue(self.cmd.is_file())
        self.assertFalse(self.cmd.with_name("debian-helper").exists())
        self.store.change(self.remove, self.links.publish)
        self.assertFalse(os.path.lexists(self.cmd))

    def test_host_commands_and_untrusted_field_codes_rejected(self):
        for value in ("../../bad", "/tmp/other", "app --x;true", "app %i", "app $(touch /tmp/p)"):
            path = self.home / "bad"
            path.write_text("[Desktop Entry]\nType=Application\nName=x\nExec=" + value)
            self.assertIsNone(entry(path))

    def test_console_wrapper_quotes_paths_and_excludes_graphical_elf(self):
        binary = self.home / "usr/bin/tool"
        binary.parent.mkdir(parents=True)
        binary.write_bytes(b"\x7fELF/lib64/ld-linux-x86-64.so.2\0libc.so.6\0")
        current = self.home / "name with ' and spaces"
        script = wrapper(self.home, current, "debian", "tool")
        self.assertIn("--inhibit-cache", script)
        self.assertIn('"$@"', script)
        binary.write_bytes(binary.read_bytes() + b"libX11.so.6")
        self.assertIn("andesite-cross run debian", wrapper(self.home, current, "debian", "tool"))

    def test_lookup_preserves_session(self):
        with patch.dict(os.environ, WAYLAND_DISPLAY="wayland-9", DBUS_SESSION_BUS_ADDRESS="test"):
            env = environment(self.home, "debian", Path("/some/app"))
        self.assertEqual(env["HOME"], str(self.home))
        self.assertEqual(env["WAYLAND_DISPLAY"], "wayland-9")
        self.assertEqual(env["DBUS_SESSION_BUS_ADDRESS"], "test")
        self.assertIn(str(self.home / "usr/share"), env["XDG_DATA_DIRS"])
        binary = self.home / "test"
        binary.write_bytes(b"\x7fELF\x02\x01" + bytes(12) + b"\x3e\x00libX11.so.6\0")
        binary.chmod(0o755)
        self.assertTrue(x11_only(binary))
        with self.assertRaisesRegex(ValueError, "runtime"):
            command(self.home, binary, ["test"])
        with self.assertRaises(ValueError):
            store_for("../bad")


if __name__ == "__main__":
    unittest.main()
