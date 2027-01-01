"""The bzip2 recipe must keep manual pages for all the installed commands."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class Bzip2Manpages(unittest.TestCase):
    def test_aliases_survive_package_and_compression(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pkg = root / "pkg"
            pages = ("bzip2", "bzdiff", "bzgrep", "bzmore")
            for page in pages:
                (root / (page + ".1")).write_text(f"Manual for {page}\n")
            (root / "libbz2.so.1.0.8").touch()
            # Model upstream make install, whose legacy man location and absolute
            # executable symlinks the real packaging function must replace.
            make = """
make() {
    mkdir -p "$PKG/usr/bin" "$PKG/usr/lib" "$PKG/usr/man/man1"
    for page in bzip2 bzdiff bzgrep bzmore; do
        cp "$page.1" "$PKG/usr/man/man1/"
    done
    for pair in bzcmp:bzdiff bzegrep:bzgrep bzfgrep:bzgrep bzless:bzmore; do
        alias=${pair%:*}; target=${pair#*:}
        ln -s "$PKG/usr/bin/$target" "$PKG/usr/bin/$alias"
        echo ".so man1/$target.1" >"$PKG/usr/man/man1/$alias.1"
    done
}
"""
            recipe = TOP / "packages/bzip2/recipe.sh"
            subprocess.run(
                ["bash", "-ec", make + '\n. "$1"; package', "test", str(recipe)],
                cwd=root, env=dict(os.environ, PKG=str(pkg)),
                check=True, timeout=15, capture_output=True)
            # Use the same man-page compression and link rewriting as mkpkg.
            builder = SimpleNamespace(r=SimpleNamespace(name="bzip2"))
            andesite.Builder.tidy(builder, "bzip2", pkg)

            man = pkg / "usr/share/man/man1"
            for alias, target in {
                "bunzip2": "bzip2", "bzcat": "bzip2", "bzip2recover": "bzip2",
                "bzcmp": "bzdiff", "bzegrep": "bzgrep", "bzfgrep": "bzgrep",
                "bzless": "bzmore",
            }.items():
                with self.subTest(alias=alias):
                    link = man / (alias + ".1.gz")
                    self.assertTrue(link.is_symlink())
                    self.assertEqual(os.readlink(link), target + ".1.gz")
                    self.assertEqual(gzip.decompress(link.read_bytes()), (root / (target + ".1")).read_bytes())


if __name__ == "__main__":
    unittest.main()
