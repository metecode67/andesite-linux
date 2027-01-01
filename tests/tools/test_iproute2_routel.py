"""iproute2 must not package the Python-only routel helper or its manual page."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


class Iproute2Routel(unittest.TestCase):
    def test_routel_and_its_manpage_are_removed_but_ip_remains(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pkg = root / "pkg"
            # Model the files installed by upstream make install.
            make = """
make() {
    mkdir -p "$PKG/usr/bin" "$PKG/usr/share/man/man8"
    : >"$PKG/usr/bin/ip"
    : >"$PKG/usr/bin/routel"
    : >"$PKG/usr/share/man/man8/ip.8"
    : >"$PKG/usr/share/man/man8/routel.8"
    : >"$PKG/usr/share/man/man8/arpd.8"
}
"""
            recipe = TOP / "packages/iproute2/recipe.sh"
            subprocess.run(
                ["bash", "-ec", make + '\n. "$1"; package', "test", str(recipe)],
                cwd=root, env=dict(os.environ, PKG=str(pkg)),
                check=True, timeout=15, capture_output=True)

            self.assertTrue((pkg / "usr/bin/ip").is_file())
            self.assertFalse((pkg / "usr/bin/routel").exists())
            self.assertTrue((pkg / "usr/share/man/man8/ip.8").is_file())
            self.assertFalse((pkg / "usr/share/man/man8/routel.8").exists())
            self.assertFalse((pkg / "usr/share/man/man8/arpd.8").exists())


if __name__ == "__main__":
    unittest.main()
