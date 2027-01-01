"""Keep network lookup tables installed, packaged as editable configuration."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class Netbase(unittest.TestCase):
    def test_base_installs_network_data(self):
        self.assertIn("netbase", andesite.Recipe("base").depends)
        self.assertEqual(set(andesite.Recipe("netbase").vars["conffiles"]),
                         {"/etc/services", "/etc/protocols", "/etc/rpc", "/etc/ethertypes"})

    def test_package_copies_data_and_license(self):
        recipe = TOP / "packages/netbase/recipe.sh"
        with tempfile.TemporaryDirectory() as tmp:
            src, dst = Path(tmp) / "src", Path(tmp) / "pkg"
            upstream = src / "work"
            (upstream / "etc").mkdir(parents=True)
            (upstream / "debian").mkdir()
            files = {
                "etc/services": upstream / "etc/services",
                "etc/protocols": upstream / "etc/protocols",
                "etc/rpc": upstream / "etc/rpc",
                "etc/ethertypes": upstream / "etc/ethertypes",
                "usr/share/licenses/netbase/copyright": upstream / "debian/copyright",
                "usr/share/licenses/netbase/GPL-2.0": src / "netbase-GPL-2.0.txt",
            }
            for path, source in files.items():
                source.write_text(path + "\n")
            subprocess.run(["bash", "-ec", 'source "$1"; package', "bash", str(recipe)],
                           env={**os.environ, "PKG": str(dst), "SRC": str(src)},
                           cwd=upstream, check=True)
            self.assertEqual({p.relative_to(dst).as_posix() for p in dst.rglob("*") if p.is_file()},
                             set(files))
            for path, source in files.items():
                self.assertEqual((dst / path).read_bytes(), source.read_bytes())
                self.assertEqual((dst / path).stat().st_mode & 0o777, 0o644)


if __name__ == "__main__":
    unittest.main()
