"""Exercise the actual linux-firmware packaging recipe on a tiny WHENCE fixture."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
RECIPE = TOP / "packages/linux-firmware/recipe.sh"


class Firmware(unittest.TestCase):
    def test_link_whitespace(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            src, pkg, subpkg = (root / p for p in ("src", "pkg", "nvidia"))
            source = src / "nvidia/gm200/acr/bl.bin"
            source.parent.mkdir(parents=True)
            source.write_bytes(b"firmware fixture")
            # This double-space separator occurs verbatim in WHENCE 20261224.
            # Also preserve ordinary and escaped-space link names, as used by
            # other WHENCE entries.
            (src / "WHENCE").write_text(
                "File: nvidia/gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/bl.bin  -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/control.bin -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/escaped\\ name.bin -> ../../gm200/acr/bl.bin\n"
                "Link: nvidia/gm206/acr/tab.bin\t->\t../../gm200/acr/bl.bin\n"
            )
            (src / "LICENSE").touch()
            (src / "LICENSES").mkdir()
            (src / "LICENSES/fixture").touch()
            env = dict(os.environ, SRC=str(src), PKG=str(pkg),
                       SUBPKG=str(subpkg), JOBS="2")
            subprocess.run(
                ["bash", "-ec", '. "$1"; package; package_linux_firmware_nvidia',
                 "firmware", str(RECIPE)], env=env, cwd=src, check=True, timeout=15)
            firmware = subpkg / "usr/lib/firmware/nvidia"
            actual = firmware / "gm206/acr"
            self.assertEqual(
                {p.name for p in actual.iterdir()},
                {"bl.bin.zst", "control.bin.zst", "escaped name.bin.zst", "tab.bin.zst"})
            for link in actual.iterdir():
                with self.subTest(link=link.name):
                    self.assertTrue(link.is_symlink())
                    self.assertEqual(link.resolve(strict=True), firmware / "gm200/acr/bl.bin.zst")
                    self.assertEqual(
                        subprocess.check_output(["zstd", "-qdc", str(link.resolve(strict=True))]),
                        source.read_bytes())


if __name__ == "__main__":
    unittest.main()
