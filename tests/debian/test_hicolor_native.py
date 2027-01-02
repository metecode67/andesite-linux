"""Explicit foreign icon-theme requirements need their native data packages."""
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

from test_fontconfig_native import Catalogue, record
from convert import System, settle, write
from resolve import Unavailable, resolve


class NativeHicolor(unittest.TestCase):
    def setUp(self):
        # Reduced inert metadata for Debian GTK's explicit dependencies.
        self.catalogue = Catalogue(
            record("gtk-client", "libgtk-3-0t64"),
            record("libgtk-3-0t64", "adwaita-icon-theme, hicolor-icon-theme, shared-mime-info, libglib2.0-0t64, libc6"),
            record("hicolor-icon-theme"), record("adwaita-icon-theme", "hicolor-icon-theme"),
            record("shared-mime-info"), record("libglib2.0-0t64", "libc6"), record("libc6"),
            record("icon-client", "hicolor-icon-theme, libc6"),
            record("adwaita-client", "adwaita-icon-theme, libc6"),
            record("adwaita-icon-theme-legacy", "hicolor-icon-theme"),
            record("unrelated", "libc6, systemd"),
        )

    def test_gtk_keeps_foreign_libraries_and_native_data_dependencies(self):
        chosen, needs, native = resolve(self.catalogue, ["gtk-client"])
        self.assertEqual(set(chosen), {"gtk-client", "libgtk-3-0t64", "libglib2.0-0t64", "libc6"})
        self.assertEqual(needs["gtk-client"], ["libgtk-3-0t64"])
        self.assertEqual(set(needs["libgtk-3-0t64"]), {"libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {"libgtk-3-0t64": {"adwaita-icon-theme", "hicolor-icon-theme", "shared-mime-info"}})

    def test_hicolor_only_client_does_not_pull_full_theme_or_mime_database(self):
        chosen, needs, native = resolve(self.catalogue, ["icon-client"])
        self.assertEqual(set(chosen), {"icon-client", "libc6"})
        self.assertEqual(needs["icon-client"], ["libc6"])
        self.assertEqual(native, {"icon-client": {"hicolor-icon-theme"}})

    def test_explicit_modern_theme_does_not_pull_foreign_gtk_or_legacy(self):
        chosen, needs, native = resolve(self.catalogue, ["adwaita-client"])
        self.assertEqual(set(chosen), {"adwaita-client", "libc6"})
        self.assertEqual(needs["adwaita-client"], ["libc6"])
        self.assertEqual(native, {"adwaita-client": {"adwaita-icon-theme"}})

    def test_explicit_legacy_theme_is_still_foreign(self):
        chosen, needs, native = resolve(self.catalogue, ["adwaita-icon-theme-legacy"])
        self.assertEqual(set(chosen), {"adwaita-icon-theme-legacy"})
        self.assertEqual(needs["adwaita-icon-theme-legacy"], [])
        self.assertEqual(native, {"adwaita-icon-theme-legacy": {"hicolor-icon-theme"}})

    def test_unrelated_and_direct_native_requests_unchanged(self):
        self.assertEqual(resolve(self.catalogue, ["unrelated"])[2], {})
        for theme in ("hicolor-icon-theme", "adwaita-icon-theme"):
            with self.subTest(theme=theme), self.assertRaisesRegex(Unavailable, f"Andesite has {theme} itself"):
                resolve(self.catalogue, [theme])

    def test_generated_metadata_names_native_data_and_foreign_libraries_separately(self):
        chosen, needs, native = resolve(self.catalogue, ["gtk-client"])
        name = "libgtk-3-0t64"
        with tempfile.TemporaryDirectory() as root:
            unpacked = ({}, [], None)
            rec = chosen[name]
            deps = settle(unpacked, rec, native.get(name, ()), System(root))
            self.assertEqual(deps, ["adwaita-icon-theme", "hicolor-icon-theme", "shared-mime-info"])
            block = write(unpacked, rec, [(n, chosen[n]["version"]) for n in needs[name]], deps, "debian", root)
            file, = Path(root).glob("*.qpk")
            data = subprocess.check_output(["zstd", "-dc", str(file)])
            with tarfile.open(fileobj=io.BytesIO(data)) as tar:
                pkginfo = tar.extractfile(".PKGINFO").read().decode()
            for text in (block, pkginfo):
                rows = [line for line in text.splitlines() if line.startswith("depend = ")]
                self.assertEqual(rows.count("depend = adwaita-icon-theme"), 1)
                self.assertEqual(rows.count("depend = hicolor-icon-theme"), 1)
                self.assertEqual(rows.count("depend = shared-mime-info"), 1)
                self.assertEqual(len(rows), 5)
                self.assertTrue(any(row.startswith("depend = debian-libglib2.0-0t64>=") for row in rows))
                self.assertTrue(any(row.startswith("depend = debian-libc6>=") for row in rows))
                self.assertFalse(any("debian-hicolor-icon-theme" in row for row in rows))
                self.assertFalse(any("debian-adwaita-icon-theme" in row for row in rows))


if __name__ == "__main__":
    unittest.main()
