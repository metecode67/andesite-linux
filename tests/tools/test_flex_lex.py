"""Keep the lex linker alias installed next to the executable alias."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


class FlexLex(unittest.TestCase):
    def test_lex_library_alias(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pkg = root / "pkg"
            # Model the three upstream make install locations. The recipe
            # must add its aliases without copying or replacing libfl.
            make = """
make() {
    mkdir -p "$PKG/usr/bin" "$PKG/usr/share/man/man1" "$PKG/usr/lib"
    touch "$PKG/usr/bin/flex" "$PKG/usr/share/man/man1/flex.1"
    echo library >"$PKG/usr/lib/libfl.so.2.0.0"
    ln -s libfl.so.2.0.0 "$PKG/usr/lib/libfl.so"
}
"""
            recipe = TOP / "packages/flex/recipe.sh"
            subprocess.run(
                ["bash", "-ec", make + '\n. "$1"; package', "test", str(recipe)],
                cwd=root, env=dict(os.environ, PKG=str(pkg)),
                check=True, timeout=15, capture_output=True)
            libs = pkg / "usr/lib"
            alias = libs / "libl.so"
            self.assertTrue(alias.is_symlink())
            self.assertEqual(os.readlink(alias), "libfl.so")
            self.assertEqual(alias.resolve(strict=True), (libs / "libfl.so").resolve(strict=True))
            self.assertEqual(alias.read_text(), "library\n")
            self.assertEqual(os.readlink(pkg / "usr/bin/lex"), "flex")
            self.assertEqual(os.readlink(pkg / "usr/share/man/man1/lex.1"), "flex.1")


if __name__ == "__main__":
    unittest.main()
