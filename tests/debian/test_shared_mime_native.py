"""A foreign hard dependency on shared MIME data needs the native database."""
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

from test_fontconfig_native import Catalogue, record
from convert import System, settle, write
from resolve import Unavailable, resolve


class NativeSharedMime(unittest.TestCase):
    def setUp(self):
        # Reduced metadata for Debian GTK, which hard-depends on
        # shared-mime-info; all records and output archives are synthetic.
        self.catalogue = Catalogue(
            record("gtk-client", "libgtk-3-0t64"),
            record("libgtk-3-0t64", "libglib2.0-0t64, shared-mime-info, libc6"),
            record("libglib2.0-0t64", "libc6"), record("libc6"),
            record("shared-mime-info", "libglib2.0-0t64"),
            record("unrelated", "libglib2.0-0t64, systemd"),
        )

    def test_explicit_hard_dependency_uses_native_data_not_native_libraries(self):
        chosen, needs, native = resolve(self.catalogue, ["gtk-client"])
        self.assertEqual(set(chosen), {"gtk-client", "libgtk-3-0t64", "libglib2.0-0t64", "libc6"})
        self.assertEqual(needs["gtk-client"], ["libgtk-3-0t64"])
        self.assertEqual(set(needs["libgtk-3-0t64"]), {"libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {"libgtk-3-0t64": {"shared-mime-info"}})

    def test_no_implicit_mime_dependency_on_unrelated_program(self):
        chosen, needs, native = resolve(self.catalogue, ["unrelated"])
        self.assertEqual(set(chosen), {"unrelated", "libglib2.0-0t64", "libc6"})
        self.assertEqual(native, {})

    def test_direct_foreign_mime_request_is_still_native(self):
        with self.assertRaisesRegex(Unavailable, "Andesite has shared-mime-info itself"):
            resolve(self.catalogue, ["shared-mime-info"])

    def test_generated_qpk_and_index_preserve_foreign_library_dependencies(self):
        chosen, needs, native = resolve(self.catalogue, ["gtk-client"])
        name = "libgtk-3-0t64"
        with tempfile.TemporaryDirectory() as root:
            unpacked = ({}, [], None)
            rec = chosen[name]
            deps = settle(unpacked, rec, native.get(name, ()), System(root))
            self.assertEqual(deps, ["shared-mime-info"])
            block = write(unpacked, rec, [(n, chosen[n]["version"]) for n in needs[name]],
                          deps, "debian", root)
            file, = Path(root).glob("*.qpk")
            data = subprocess.check_output(["zstd", "-dc", str(file)])
            with tarfile.open(fileobj=io.BytesIO(data)) as tar:
                pkginfo = tar.extractfile(".PKGINFO").read().decode()
            for text in (block, pkginfo):
                rows = [line for line in text.splitlines() if line.startswith("depend = ")]
                self.assertEqual(rows.count("depend = shared-mime-info"), 1)
                self.assertEqual(len(rows), 3)
                self.assertTrue(any(row.startswith("depend = debian-libglib2.0-0t64>=") for row in rows))
                self.assertTrue(any(row.startswith("depend = debian-libc6>=") for row in rows))
                self.assertFalse(any("debian-shared-mime-info" in row for row in rows))


if __name__ == "__main__":
    unittest.main()
