"""Check kbd installs unambiguous top-level aliases for bare keymap names."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
RECIPE = TOP / "packages/kbd/recipe.sh"


class KbdKeymaps(unittest.TestCase):
    def test_ambiguous_bare_names_resolve_to_standard_layouts(self):
        # loadkeys checks files directly in the keymaps directory before
        # descending into subdirectories, and otherwise walks i386/ in
        # alphabetical order. These bare names occur more than once, so
        # without top-level aliases they select olpc/es, qwerty/cz or
        # fgGIod/trf instead of the standard layouts.
        expected = {
            "es.map.gz": "i386/qwerty/es.map.gz",
            "cz.map.gz": "i386/qwertz/cz.map.gz",
            "trf.map.gz": "i386/qwerty/trf.map.gz",
        }
        with tempfile.TemporaryDirectory(prefix="andesite-kbd.") as tmp:
            root = Path(tmp)
            pkg, binpath = root / "pkg", root / "bin"
            binpath.mkdir()
            make = binpath / "make"
            make.write_text(
                '#!/bin/sh\n'
                'set -eu\n'
                'dest=\n'
                'for arg do case $arg in DESTDIR=*) dest=${arg#DESTDIR=} ;; esac; done\n'
                '[ -n "$dest" ]\n'
                'base="$dest/usr/share/kbd/keymaps"\n'
                'mkdir -p "$base/amiga" "$base/atari" "$base/mac" "$base/sun" "$base/ppc" \\\n'
                '  "$base/i386/olpc" "$base/i386/qwerty" "$base/i386/qwertz" "$base/i386/fgGIod"\n'
                'for f in i386/olpc/es.map.gz i386/qwerty/es.map.gz \\\n'
                '  i386/qwerty/cz.map.gz i386/qwertz/cz.map.gz \\\n'
                '  i386/fgGIod/trf.map.gz i386/qwerty/trf.map.gz; do\n'
                '  : >"$base/$f"\n'
                'done\n'
                ': >"$base/amiga/amiga-de.map.gz"\n')
            make.chmod(0o755)
            env = dict(os.environ, PKG=str(pkg),
                       PATH=str(binpath) + os.pathsep + os.environ["PATH"])
            subprocess.run(
                ["bash", "-ec", '. "$1"; package', "kbd", str(RECIPE)],
                env=env, check=True, timeout=15)
            keymaps = pkg / "usr/share/kbd/keymaps"
            for alias, target in expected.items():
                with self.subTest(alias=alias):
                    path = keymaps / alias
                    self.assertTrue(path.is_symlink(), f"{alias} is not an alias")
                    self.assertEqual(os.readlink(path), target)
                    self.assertEqual(path.resolve(strict=True), keymaps / target)
            self.assertFalse((keymaps / "amiga").exists())


if __name__ == "__main__":
    unittest.main()
