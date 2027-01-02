"""Native font configuration is also needed by foreign applications outside the desktop."""
from pathlib import Path
import io
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
from convert import System, settle, write
from resolve import Unavailable, resolve


def record(name, depends=""):
    return {
        "name": name, "version": "2.15.0-2.3", "depends": depends, "predepends": "",
        "source": "", "homepage": "", "summary": "Fixture", "origin": "fixture",
        "sha256": "",
    }


class Catalogue:
    def __init__(self, *records):
        self.records = {r["name"]: r for r in records}

    def get(self, name):
        return self.records.get(name)

    def provider(self, name, op, version):
        return None


class NativeFontconfig(unittest.TestCase):
    def setUp(self):
        self.catalogue = Catalogue(
            record("renderer", "fontconfig (>= 2.15.0), libfontconfig1"),
            record("libfontconfig1", "fontconfig-config (>= 2.15.0), libc6, libfreetype6"),
            record("libc6"), record("libfreetype6", "libc6"),
            record("fontconfig"), record("fontconfig-config"),
            record("both", "fontconfig, fontconfig-config"),
            record("unrelated", "systemd"),
        )

    def test_commands_and_configuration(self):
        chosen, needs, native = resolve(self.catalogue, ["renderer"])
        self.assertIn("libfontconfig1", chosen)
        self.assertIn("libc6", chosen)
        self.assertIn("libfreetype6", chosen)
        self.assertEqual(needs["renderer"], ["libfontconfig1"])
        self.assertEqual(set(needs["libfontconfig1"]), {"libc6", "libfreetype6"})
        self.assertNotIn("fontconfig", chosen)
        self.assertNotIn("fontconfig-config", chosen)
        self.assertEqual(native, {"renderer": {"fontconfig"}, "libfontconfig1": {"fontconfig"}})

    def test_same_provider_never_added_twice(self):
        chosen, needs, native = resolve(self.catalogue, ["both"])
        self.assertEqual(set(chosen), {"both"})
        self.assertEqual(needs, {"both": []})
        self.assertEqual(native, {"both": {"fontconfig"}})

    def test_unrelated_and_direct_native_requests_unchanged(self):
        self.assertEqual(resolve(self.catalogue, ["unrelated"])[2], {})
        for native in ("fontconfig", "fontconfig-config"):
            with self.subTest(native=native), self.assertRaises(Unavailable):
                resolve(self.catalogue, [native])

    def test_generated_metadata_contains_native_dependency(self):
        chosen, needs, native = resolve(self.catalogue, ["both"])
        with tempfile.TemporaryDirectory() as root:
            unpacked = ({}, [], None)
            rec = chosen["both"]
            deps = settle(unpacked, rec, native.get("both", ()), System(root))
            self.assertEqual(deps, ["fontconfig"])
            block = write(unpacked, rec, [], deps, "debian", root)
            self.assertEqual(block.splitlines().count("depend = fontconfig"), 1)
            file, = Path(root).glob("*.qpk")
            data = subprocess.check_output(["zstd", "-dc", str(file)])
            with tarfile.open(fileobj=io.BytesIO(data)) as tar:
                pkginfo = tar.extractfile(".PKGINFO").read().decode()
            self.assertEqual(pkginfo.splitlines().count("depend = fontconfig"), 1)


if __name__ == "__main__":
    unittest.main()
