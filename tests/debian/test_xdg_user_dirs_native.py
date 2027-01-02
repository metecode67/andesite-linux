"""Explicit foreign XDG directory helpers need the native user-directory tools."""
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

from test_fontconfig_native import Catalogue, record
from convert import System, settle, write
from resolve import Unavailable, resolve


class NativeXdgUserDirs(unittest.TestCase):
    def setUp(self):
        # Reduced generated metadata for the Debian GTK directory companion
        # and a file manager which asks for it; no actual program payloads.
        self.catalogue = Catalogue(
            record("nautilus", "xdg-user-dirs-gtk, desktop-file-utils, libc6"),
            record("xdg-user-dirs-gtk", "xdg-user-dirs, libgtk-3-0t64, libglib2.0-0t64, libc6"),
            record("libgtk-3-0t64", "hicolor-icon-theme, shared-mime-info, libglib2.0-0t64, libc6"),
            record("libglib2.0-0t64", "libc6"), record("libc6"),
            record("xdg-user-dirs", "libc6"),
            record("directory-client", "xdg-user-dirs, libc6"),
            record("unrelated", "libc6, systemd"),
        )

    def test_gtk_companion_gets_native_tools_and_retains_foreign_libraries(self):
        chosen, needs, native = resolve(self.catalogue, ["nautilus"])
        self.assertEqual(set(chosen), {"nautilus", "xdg-user-dirs-gtk", "libgtk-3-0t64",
                                       "libglib2.0-0t64", "libc6"})
        self.assertEqual(set(needs["xdg-user-dirs-gtk"]), {"libgtk-3-0t64", "libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {"nautilus": {"desktop-file-utils"},
                                  "xdg-user-dirs-gtk": {"xdg-user-dirs"},
                                  "libgtk-3-0t64": {"shared-mime-info", "hicolor-icon-theme"}})

    def test_directory_only_client_does_not_pull_desktop_or_companion(self):
        chosen, needs, native = resolve(self.catalogue, ["directory-client"])
        self.assertEqual(set(chosen), {"directory-client", "libc6"})
        self.assertEqual(needs["directory-client"], ["libc6"])
        self.assertEqual(native, {"directory-client": {"xdg-user-dirs"}})

    def test_unrelated_and_direct_native_requests_unchanged(self):
        self.assertEqual(resolve(self.catalogue, ["unrelated"])[2], {})
        with self.assertRaisesRegex(Unavailable, "Andesite has xdg-user-dirs itself"):
            resolve(self.catalogue, ["xdg-user-dirs"])

    def test_generated_qpk_keeps_native_tools_and_foreign_libraries_separate(self):
        chosen, needs, native = resolve(self.catalogue, ["nautilus"])
        name = "xdg-user-dirs-gtk"
        with tempfile.TemporaryDirectory() as root:
            unpacked = ({}, [], None)
            rec = chosen[name]
            deps = settle(unpacked, rec, native.get(name, ()), System(root))
            self.assertEqual(deps, ["xdg-user-dirs"])
            block = write(unpacked, rec, [(n, chosen[n]["version"]) for n in needs[name]], deps, "debian", root)
            file, = Path(root).glob("*.qpk")
            data = subprocess.check_output(["zstd", "-dc", str(file)])
            with tarfile.open(fileobj=io.BytesIO(data)) as tar:
                pkginfo = tar.extractfile(".PKGINFO").read().decode()
            for text in (block, pkginfo):
                rows = [line for line in text.splitlines() if line.startswith("depend = ")]
                self.assertEqual(rows.count("depend = xdg-user-dirs"), 1)
                self.assertEqual(len(rows), 4)
                for library in ("libgtk-3-0t64", "libglib2.0-0t64", "libc6"):
                    self.assertTrue(any(row.startswith(f"depend = debian-{library}>=") for row in rows))
                self.assertFalse(any("debian-xdg-user-dirs>=" in row for row in rows))


if __name__ == "__main__":
    unittest.main()
