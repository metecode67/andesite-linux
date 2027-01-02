#!/usr/bin/env python3
"""Tests of files that foreign packages look for in another place."""
import contextlib
import tarfile
import unittest

from test_debian import Base


class Places(Base):
    def test_supertux_data_beside_usr_bin(self):
        lines, info, content = self.make({
            "usr/share/games/supertux2/credits.stxt": b"credits",
            "usr/games/supertux2": (b"#!/bin/sh\n", 0o755),
        })
        self.assertEqual(content["usr/share/games/supertux2/credits.stxt"], b"credits")
        self.assertIn("usr/bin/supertux2", content)
        self.assertEqual(lines["usr/bin/share/games/supertux2"][5], "/usr/share/games/supertux2")
        self.assertEqual(info["command"], ["supertux2"])

    def test_separate_data_package_makes_the_same_path(self):
        lines, _, content = self.make({"usr/share/games/supertux2/credits.stxt": b"credits"})
        self.assertEqual(content["usr/share/games/supertux2/credits.stxt"], b"credits")
        self.assertEqual(lines["usr/bin/share/games/supertux2"][5], "/usr/share/games/supertux2")
        self.assertNotIn("usr/bin/supertux2", lines)
        self.assertNotIn("usr/bin/share/games/other", self.make({"usr/share/games/other/data": b"x"})[0])  # others find theirs

    def test_pkexec_menu_entry_is_left_out(self):
        normal = b"[Desktop Entry]\nType=Application\nName=BleachBit\nExec=bleachbit %U\nTryExec=bleachbit\n"
        root = b"[Desktop Entry]\nType=Application\nName=BleachBit (as root)\nExec=pkexec bleachbit\nTryExec=pkexec\n"
        lines, info, content = self.make({
            "usr/share/applications/org.bleachbit.BleachBit.desktop": normal,
            "usr/share/applications/bleachbit-root.desktop": root,
            "usr/bin/bleachbit": (b"#!/usr/bin/python3\n", 0o755),
        })
        self.assertEqual(content["usr/share/applications/org.bleachbit.BleachBit.desktop"], normal)
        self.assertNotIn("usr/share/applications/bleachbit-root.desktop", lines)
        self.assertNotIn("usr/share/applications/bleachbit-root.desktop", content)
        self.assertEqual(info["app"], ["org.bleachbit.BleachBit.desktop\tBleachBit\t\t\t"])

    def test_pkexec_through_env_or_absolute_path_is_left_out(self):
        for exec_line in (b"Exec=/usr/bin/pkexec tool\n", b"Exec=env FOO=1 pkexec tool\n", b"Exec=env -i A=1 B=2 /usr/bin/pkexec tool\n",
                          b"Exec=env -u A pkexec tool\n",
                          b"Exec=tool\nTryExec=/usr/bin/pkexec\n"):
            with self.subTest(exec_line):
                entry = b"[Desktop Entry]\nType=Application\nName=Root tool\n" + exec_line
                lines, info, _ = self.make({"usr/share/applications/root.desktop": entry})
                self.assertNotIn("usr/share/applications/root.desktop", lines)
                self.assertNotIn("app", info)
        # the word alone does not count
        _, info, _ = self.make({"usr/share/applications/a.desktop": b"[Desktop Entry]\nType=Application\nName=A\nExec=a --with pkexec\n"})
        self.assertEqual(info["app"], ["a.desktop\tA\t\t\t"])

    def test_menu_entries_that_are_hard_links(self):
        user = b"[Desktop Entry]\nType=Application\nName=Tool\nExec=tool\n"
        root = b"[Desktop Entry]\nType=Application\nName=Root tool\nExec=pkexec tool\n"
        lines, info, content = self.make({
            "usr/share/applications/tool.desktop": user,
            "usr/share/applications/other.desktop": (tarfile.LNKTYPE, "./usr/share/applications/tool.desktop"),
            "usr/share/applications/root.desktop": root,
            "usr/share/applications/root2.desktop": (tarfile.LNKTYPE, "./usr/share/applications/root.desktop"),
            "usr/share/tool/root.desktop": (tarfile.LNKTYPE, "./usr/share/applications/root.desktop"),
        })
        self.assertEqual(info["app"], ["tool.desktop\tTool\t\t\t", "other.desktop\tTool\t\t\t"])
        self.assertFalse([p for p in lines if p.startswith("usr/share/applications/root")])
        self.assertEqual(content["usr/share/tool/root.desktop"], root)

    def test_ghc_package_conf_is_moved_out_of_var(self):
        lines, info, content = self.make({
            "usr/bin/ghc": (b"#!/bin/sh\n", 0o755),
            "usr/lib/ghc/lib/package.conf.d": (tarfile.SYMTYPE, "../../../../var/lib/ghc/package.conf.d"),
            "var/lib/ghc/package.conf.d/base-4.18.2.1.conf": b"name: base\n",
        })
        self.assertIn("usr/lib/ghc/lib/package.conf.d/base-4.18.2.1.conf", content)
        self.assertEqual(content["usr/lib/ghc/lib/package.conf.d/base-4.18.2.1.conf"], b"name: base\n")
        self.assertEqual(lines["usr/lib/ghc/lib/package.conf.d"][0], "d")  # the link became a real directory
        self.assertFalse([p for p in lines if p.startswith("var/")])

    def test_haskell_library_installs_its_config(self):
        lines, _, content = self.make({"usr/lib/x86_64-linux-gnu/libHSfoo.so": b"lib", "var/lib/ghc/package.conf.d/foo-1.0.conf": b"name: foo\n"})
        self.assertEqual(content["usr/lib/ghc/lib/package.conf.d/foo-1.0.conf"], b"name: foo\n")
        self.assertNotIn("var/lib/ghc/package.conf.d/foo-1.0.conf", lines)

    def test_link_to_moved_var_file_points_to_new_place(self):
        lines, _, content = self.make({
            "var/lib/ghc/package.conf.d/foo.conf": b"name: foo\n",
            "usr/share/foo/default.conf": (tarfile.SYMTYPE, "/var/lib/ghc/package.conf.d/foo.conf"),
        })
        self.assertEqual(lines["usr/share/foo/default.conf"][5], "/usr/lib/ghc/lib/package.conf.d/foo.conf")
        self.assertEqual(content["usr/lib/ghc/lib/package.conf.d/foo.conf"], b"name: foo\n")


if __name__ == "__main__":
    with contextlib.suppress(KeyboardInterrupt):
        unittest.main()
