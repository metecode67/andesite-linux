"""Offline checks for library requirements from downloaded packages."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
import sonames  # noqa: E402


class Libraries(unittest.TestCase):
    def test_candidates(self):
        self.assertEqual(sonames.candidates("libgtk-3.so.0()(64bit)"), ("libgtk-3-0", "libgtk-3-0t64"))
        self.assertEqual(sonames.candidates("libstdc++.so.6(GLIBCXX_3.4.30)(64bit)"), ("libstdc++6", "libstdc++6t64"))
        self.assertEqual(sonames.candidates("libX11.so.6"), ("libx11-6", "libx11-6t64"))

    def test_unrecognized(self):
        for item in ("../libgtk-3.so.0", "libx.so.2\n", "libx.so", "libx.so.3; echo", "libx.so.1" + "0" * 10000):
            with self.subTest(item=item[:32]):
                self.assertEqual(sonames.candidates(item), ())

    def test_versions_are_numeric(self):
        needs = ["libm.so.6(GLIBC_2.9)(64bit)", "libc.so.6(GLIBC_2.34)(64bit)", "libc.so.6(GLIBC_2.2.5)"]
        self.assertEqual(sonames.minimum_glibc(iter(needs)), "2.34")
        self.assertIsNone(sonames.minimum_glibc(["libc.so.6()", "libstdc++.so.6(GLIBCXX_3.4)"]))


if __name__ == "__main__":
    unittest.main()
