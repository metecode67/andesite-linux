#!/usr/bin/env python3
"""Tests of the names for the libraries of downloaded programs."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
import sonames  # noqa: E402

# The library and its package. All but those of the last two lines were looked up in the lists of files of
# Ubuntu's packages, which have the same names
DEBIAN_13 = """
libc.so.6 libc6, libm.so.6 libc6, libdl.so.2 libc6, libpthread.so.0 libc6, librt.so.1 libc6, ld-linux-x86-64.so.2 libc6, libstdc++.so.6 libstdc++6,
libgcc_s.so.1 libgcc-s1, libz.so.1 zlib1g, libbz2.so.1.0 libbz2-1.0, liblzma.so.5 liblzma5, libssl.so.3 libssl3t64, libcrypto.so.3 libssl3t64,
libglib-2.0.so.0 libglib2.0-0t64, libgio-2.0.so.0 libglib2.0-0t64, libgobject-2.0.so.0 libglib2.0-0t64, libgtk-3.so.0 libgtk-3-0t64, libgdk-3.so.0 libgtk-3-0t64,
libgtk-4.so.1 libgtk-4-1, libgdk_pixbuf-2.0.so.0 libgdk-pixbuf-2.0-0, libpangocairo-1.0.so.0 libpangocairo-1.0-0, libcairo.so.2 libcairo2, libX11.so.6 libx11-6,
libX11-xcb.so.1 libx11-xcb1, libxcb-dri3.so.0 libxcb-dri3-0, libGL.so.1 libgl1, libEGL.so.1 libegl1, libgbm.so.1 libgbm1, libdrm.so.2 libdrm2,
libasound.so.2 libasound2t64, libcups.so.2 libcups2t64, libdbus-1.so.3 libdbus-1-3, libnss3.so libnss3, libsmime3.so libnss3, libnspr4.so libnspr4,
libcurl.so.4 libcurl4t64, libsqlite3.so.0 libsqlite3-0, libpng16.so.16 libpng16-16t64, libtinfo.so.6 libtinfo6,
libjpeg.so.62 libjpeg62-turbo, libicuuc.so.76 libicu76, libicui18n.so.76 libicu76,
libQt5Core.so.5 libqt5core5t64, libQt6Core.so.6 libqt6core6t64, libboost_filesystem.so.1.83.0 libboost-filesystem1.83.0
"""


class Libraries(unittest.TestCase):
    def test_debian_13(self):
        for line in DEBIAN_13.replace("\n", " ").split(","):
            library, package = line.split()
            with self.subTest(library):
                self.assertIn(package, sonames.candidates(library))
                self.assertEqual(sonames.candidates(f"{library}()(64bit)"), sonames.candidates(library))

    def test_as_an_rpm_writes_it(self):
        self.assertEqual(sonames.candidates("libgtk-3.so.0()(64bit)"), ("libgtk-3-0", "libgtk-3-0t64"))
        self.assertEqual(sonames.candidates("libstdc++.so.6(GLIBCXX_3.4.30)(64bit)")[0], "libstdc++6")

    def test_what_is_no_library(self):
        for item in ("../libgtk-3.so.0", "libx.so.2\n", "libx.so", "libx.so.3; echo", "rtld(GNU_HASH)", "/bin/sh", "", "ld-other.so.2",
                     "libx.so.1" + "0" * 10000):
            with self.subTest(item[:32]):
                self.assertEqual(sonames.candidates(item), ())

    def test_glibc(self):
        def least(*needs):
            return sonames.minimum_glibc(iter(needs))
        self.assertEqual(least("libm.so.6(GLIBC_2.9)(64bit)", "libc.so.6(GLIBC_2.34)(64bit)", "libc.so.6(GLIBC_2.2.5)"), "2.34")
        self.assertEqual(least("libc.so.6(GLIBC_2.17)(64bit)", "ld-linux-x86-64.so.2(GLIBC_2.35)(64bit)"), "2.35")
        self.assertEqual(least("libc.so.6(GLIBC_2.17)(64bit)", "libc.so.6(GLIBC_ABI_DT_RELR)(64bit)"), "2.36")
        self.assertIsNone(least("libc.so.6()(64bit)", "libstdc++.so.6(GLIBCXX_3.4)", "libother.so.1(GLIBC_9.9)", "libc.so.6(GLIBC_PRIVATE)"))


if __name__ == "__main__":
    unittest.main()
