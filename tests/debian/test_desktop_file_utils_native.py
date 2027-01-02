"""Foreign file managers explicitly requiring desktop-file-utils need the native tools."""
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

from test_fontconfig_native import Catalogue, record
from convert import System, settle, write
from resolve import Unavailable, resolve


class NativeDesktopFileUtils(unittest.TestCase):
    def setUp(self):
        # Reduced generated metadata from the kinds of hard dependencies
        # used by Debian Thunar and Nautilus; no actual Debian payloads.
        self.catalogue = Catalogue(
            record("thunar", "desktop-file-utils, libgtk-3-0t64, libc6"),
            record("nautilus", "desktop-file-utils (>= 0.7), libglib2.0-0t64, libc6"),
            record("libgtk-3-0t64", "hicolor-icon-theme, shared-mime-info, libglib2.0-0t64, libc6"),
            record("libglib2.0-0t64", "libc6"), record("libc6"),
            record("desktop-file-utils", "libglib2.0-0t64, libc6"),
            record("gtk-client", "libgtk-3-0t64"),
            record("unrelated", "libc6, systemd"),
        )

    def test_file_manager_gets_native_tools_and_keeps_foreign_libraries(self):
        chosen, needs, native = resolve(self.catalogue, ["thunar"])
        self.assertEqual(set(chosen), {"thunar", "libgtk-3-0t64", "libglib2.0-0t64", "libc6"})
        self.assertEqual(set(needs["thunar"]), {"libgtk-3-0t64", "libc6"})
        self.assertEqual(set(needs["libgtk-3-0t64"]), {"libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {"thunar": {"desktop-file-utils"},
                                  "libgtk-3-0t64": {"shared-mime-info", "hicolor-icon-theme"}})

    def test_explicit_legacy_version_requirement_uses_native_provider(self):
        chosen, needs, native = resolve(self.catalogue, ["nautilus"])
        self.assertEqual(set(chosen), {"nautilus", "libglib2.0-0t64", "libc6"})
        self.assertEqual(set(needs["nautilus"]), {"libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {"nautilus": {"desktop-file-utils"}})

    def test_no_implicit_tools_dependency_or_foreign_native_request(self):
        self.assertEqual(resolve(self.catalogue, ["gtk-client"])[2],
                         {"libgtk-3-0t64": {"shared-mime-info", "hicolor-icon-theme"}})
        self.assertEqual(resolve(self.catalogue, ["unrelated"])[2], {})
        with self.assertRaisesRegex(Unavailable, "Andesite has desktop-file-utils itself"):
            resolve(self.catalogue, ["desktop-file-utils"])

    def test_generated_qpk_keeps_native_tools_and_foreign_libraries_separate(self):
        chosen, needs, native = resolve(self.catalogue, ["nautilus"])
        name = "nautilus"
        with tempfile.TemporaryDirectory() as root:
            unpacked = ({}, [], None)
            rec = chosen[name]
            deps = settle(unpacked, rec, native.get(name, ()), System(root))
            self.assertEqual(deps, ["desktop-file-utils"])
            block = write(unpacked, rec, [(n, chosen[n]["version"]) for n in needs[name]], deps, "debian", root)
            file, = Path(root).glob("*.qpk")
            data = subprocess.check_output(["zstd", "-dc", str(file)])
            with tarfile.open(fileobj=io.BytesIO(data)) as tar:
                pkginfo = tar.extractfile(".PKGINFO").read().decode()
            for text in (block, pkginfo):
                rows = [line for line in text.splitlines() if line.startswith("depend = ")]
                self.assertEqual(rows.count("depend = desktop-file-utils"), 1)
                self.assertEqual(len(rows), 3)
                self.assertTrue(any(row.startswith("depend = debian-libglib2.0-0t64>=") for row in rows))
                self.assertTrue(any(row.startswith("depend = debian-libc6>=") for row in rows))
                self.assertFalse(any("debian-desktop-file-utils" in row for row in rows))


if __name__ == "__main__":
    unittest.main()
