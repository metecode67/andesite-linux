import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
from packages import change
from launch import launch
from store import Store
from test_cross_store import payload

SHARE = "usr/lib/libreoffice/share/"
CONFIG = "etc/libreoffice/registry/main.xcd"
REGISTRY = SHARE + "registry/main.xcd"


class OfficeTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.store = Store(Path(temp.name) / "debian")
        self.root = self.store.current / "files"
        self.items = [(SHARE + ".registry/main.xcd", b"default"), (REGISTRY, "/" + CONFIG)]

    def install(self):
        def fetch(work, name, rec):
            path = work / name
            items = self.items if name == "libreoffice-common" else [("bin/" + name, b"x")]
            path.write_bytes(payload(*items).read())
            return path

        index = {p: {"Version": "1", "SHA256": p} for p in ("libreoffice-common", "app", "libc6")}
        with patch("packages.fetch", side_effect=fetch), patch(
                "packages.data_member", side_effect=lambda path: path.open("rb")):
            change(self.store, "install", "app", index)
            change(self.store, "install", "libreoffice-common", index)
            change(self.store, "update", "libreoffice-common", index)

    @patch("packages.os.geteuid", return_value=1000)
    def test_registry_survives_reuse_and_is_removed_with_office(self, _uid):
        self.install()
        self.assertEqual((self.root / REGISTRY).read_bytes(), b"default")
        self.assertTrue((self.root / REGISTRY).resolve().is_relative_to(self.root.resolve()))
        change(self.store, "remove", "libreoffice-common")
        self.assertFalse(os.path.lexists(self.root / CONFIG))
        self.assertTrue((self.root / "bin/app").exists())

    @patch("packages.os.geteuid", return_value=1000)
    def test_shipped_config_wins(self, _uid):
        self.items.append((CONFIG, b"shipped"))
        self.install()
        self.assertEqual((self.root / REGISTRY).read_bytes(), b"shipped")

    @patch("packages.os.geteuid", return_value=1000)
    def test_no_write_through_config_directory_link(self, _uid):
        self.items.append(("etc/libreoffice", "/other"))
        with self.assertRaisesRegex(ValueError, "Link in package path"):
            self.install()
        self.assertEqual(list(self.store.read()["requests"]), ["app"])

    @patch("launch.os.geteuid", return_value=1000)
    def test_headless_requests_do_not_force_a_display(self, _uid):
        binary = self.root / "usr/bin/libreoffice"
        with patch.dict(os.environ, {"WAYLAND_DISPLAY": "wayland-1"}, clear=True), patch(
                "launch.directory", return_value=self.store.path), patch(
                "launch.command", return_value=["loader"]), patch(
                "launch.x11_only", return_value=False), patch("launch.os.execve") as execute:
            for option in ("--headless", "--convert-to", "--cat"):
                launch("debian", binary, ["libreoffice", option])
                self.assertNotIn("SAL_USE_VCLPLUGIN", execute.call_args.args[2])
            launch("debian", binary, ["libreoffice", "--writer"])
            self.assertEqual(execute.call_args.args[2]["SAL_USE_VCLPLUGIN"], "gtk3")
            os.environ["SAL_USE_VCLPLUGIN"] = "svp"
            launch("debian", binary, ["libreoffice"])
            self.assertEqual(execute.call_args.args[2]["SAL_USE_VCLPLUGIN"], "svp")


if __name__ == "__main__":
    unittest.main()
