"""Fixed-width requests and explicitly named faces keep their intended priority."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from xml.sax.saxutils import escape

PACKAGE = Path(__file__).resolve().parents[2] / "packages/andesite-fonts"


class FontSpacing(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        subprocess.run(["bash", "-eu", "-c", '. "$RECIPE/recipe.sh"; package'],
                       env={**os.environ, "DISTRO_VERSION": "test", "PKG": str(self.root),
                            "RECIPE": str(PACKAGE)}, check=True)
        self.conf = self.root / "etc/fonts/conf.d"

    def test_rule_is_enabled_before_the_proportional_fallback(self):
        installed = self.conf / "47-andesite-spacing.conf"
        self.assertTrue(installed.is_symlink())
        rule = self.root / os.readlink(installed).lstrip("/")
        self.assertEqual(rule.read_bytes(), (PACKAGE / installed.name).read_bytes())
        self.assertLess(installed.name, "49-sansserif.conf")

    @unittest.skipUnless(shutil.which("fc-pattern"), "fontconfig tools not installed")
    def test_fixed_width_fallback_is_weak_and_specific(self):
        # Use only the staged rules and a small version of the legacy
        # proportional fallback. No host fonts, config or caches are needed.
        rules = {p.name: "<include>" + escape(str(self.root / os.readlink(p).lstrip("/")))
                 + "</include>" for p in self.conf.iterdir() if p.is_symlink()}
        rules["49-sansserif.conf"] = """<match target="pattern">
          <test qual="all" name="family" compare="not_eq"><string>monospace</string></test>
          <edit name="family" mode="append_last"><string>sans-serif</string></edit>
        </match>"""
        file = self.root / "test.conf"
        file.write_text("<fontconfig>" + "\n".join(rules[k] for k in sorted(rules)) + "</fontconfig>")
        for query, first in [(":spacing=100", "JetBrains Mono"), ("Chosen:spacing=100", "Chosen"),
                             (r"sans\-serif:spacing=100", "Inter Variable"),
                             (":spacing=90", "Inter Variable"), (":spacing=110", "Inter Variable"),
                             (r"sans\-serif", "Inter Variable"), ("monospace", "JetBrains Mono")]:
            with self.subTest(query=query):
                result = subprocess.run(["fc-pattern", "-c", "-f", "%{family[0]}", query],
                                        env={"PATH": os.environ["PATH"], "LC_ALL": "C",
                                             "HOME": str(self.root), "FONTCONFIG_FILE": str(file)},
                                        capture_output=True, text=True, check=True)
                self.assertEqual(result.stdout, first, result.stderr)


if __name__ == "__main__":
    unittest.main()
