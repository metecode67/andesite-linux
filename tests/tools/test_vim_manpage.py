"""Check the man page shipped with Andesite's vi command alias."""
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


class VimManpage(unittest.TestCase):
    def test_vi_alias_survives_staging_and_compression(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pkg = root / "pkg"
            src = root / "vim-src"
            src.mkdir()
            (root / "vimrc").write_text("")
            # Minimal output of upstream make install. Vim installs vim.1;
            # vi is the distribution's own alias, not an upstream target.
            for path in ("usr/bin/vim", "usr/share/applications/gvim.desktop",
                         "usr/share/man/man1/vim.1"):
                dest = pkg / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text("fixture\n")
            subprocess.run(["bash", "-ec", 'make() { :; }; . "$1"; package',
                            "test", str(TOP / "packages/vim/recipe.sh")],
                           cwd=src, env=dict(os.environ, PKG=str(pkg)), check=True)
            andesite.Builder.tidy(SimpleNamespace(r=SimpleNamespace(name="vim")), "vim", pkg)
            self.assertEqual(os.readlink(pkg / "usr/bin/vi"), "vim")
            alias = pkg / "usr/share/man/man1/vi.1.gz"
            self.assertTrue(alias.is_symlink(), "missing manual alias for vi")
            self.assertEqual(os.readlink(alias), "vim.1.gz")
            self.assertEqual(gzip.decompress(alias.read_bytes()), b"fixture\n")


if __name__ == "__main__":
    unittest.main()
