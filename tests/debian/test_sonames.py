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

    def test_common_debian_providers(self):
        # Debian 13 amd64 package file manifests: real ABI names don't always
        # follow the stem+version naming scheme. They are still only hints.
        providers = {
            "libz.so.1": "zlib1g",
            "libgcc_s.so.1(GCC_3.0)(64bit)": "libgcc-s1",
            "libcrypto.so.3(OPENSSL_3.0.0)(64bit)": "libssl3t64",
            "libxml2.so.2": "libxml2",
            "libjpeg.so.62": "libjpeg62-turbo",
            "ld-linux-x86-64.so.2(GLIBC_2.3)(64bit)": "libc6",
            "ld-linux.so.2": "libc6",
            "libc.so.6": "libc6", "libm.so.6": "libc6",
            "libdl.so.2": "libc6", "libpthread.so.0": "libc6",
            "librt.so.1": "libc6", "libresolv.so.2": "libc6",
            "libmvec.so.1": "libc6", "libutil.so.1": "libc6", "libanl.so.1": "libc6",
        }
        for requirement, package in providers.items():
            with self.subTest(requirement=requirement):
                candidates = sonames.candidates(requirement)
                self.assertIn(package, candidates)
                self.assertEqual(len(candidates), len(set(candidates)))
        # The aliases refer to an ABI, not every version of a library.
        self.assertNotIn("zlib1g", sonames.candidates("libz.so.99"))
        self.assertNotIn("libc6", sonames.candidates("ld-linux.so.99"))

    def test_unrecognized(self):
        for item in ("../libgtk-3.so.0", "libx.so.2\n", "libx.so", "libx.so.3; echo", "libx.so.1" + "0" * 10000):
            with self.subTest(item=item[:32]):
                self.assertEqual(sonames.candidates(item), ())

    def test_versions_are_numeric(self):
        needs = ["libm.so.6(GLIBC_2.9)(64bit)", "libc.so.6(GLIBC_2.34)(64bit)", "libc.so.6(GLIBC_2.2.5)"]
        self.assertEqual(sonames.minimum_glibc(iter(needs)), "2.34")
        self.assertIsNone(sonames.minimum_glibc(["libc.so.6()", "libstdc++.so.6(GLIBCXX_3.4)"]))
        loader = ["libc.so.6(GLIBC_2.2.5)(64bit)", "ld-linux-x86-64.so.2(GLIBC_2.3)(64bit)",
                  "ld-linux.so.2(GLIBC_2.4)", "libc.so.6(GLIBC_PRIVATE)(64bit)"]
        self.assertEqual(sonames.minimum_glibc(loader), "2.4")


if __name__ == "__main__":
    unittest.main()
