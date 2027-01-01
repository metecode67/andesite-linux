#!/usr/bin/env python3
"""F2: a menu package must bring the program that its menu entry starts."""
import unittest

from test_debian import resolve


class Catalogue:
    def __init__(self):
        self.records = {}

    def add(self, name, depends="", shared=False):
        self.records[name] = dict(name=name, version="1", predepends="", depends=depends,
                                  shared=shared)

    def get(self, name):
        return self.records.get(name)

    def provider(self, name, op, version):
        return None

    def has_app(self, name):
        return name in ("doublecmd-common", "lazarus-ide-4.0", "i386-lazarus-ide-4.0")


class Beside(unittest.TestCase):
    def doublecmd(self):
        c = Catalogue()
        # Debian 13's doublecmd.desktop and launcher are in common. Common
        # only recommends one backend, while each backend depends on common.
        c.add("doublecmd-common", shared=True)
        c.add("doublecmd-gtk", depends="doublecmd-common")
        c.add("doublecmd-qt", depends="doublecmd-common")
        return c

    def test_doublecmd_menu_brings_one_backend(self):
        c = self.doublecmd()
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-gtk"})
        self.assertIn("doublecmd-gtk", needs["doublecmd-common"])


    def test_doublecmd_honours_requested_backend_and_dependency(self):
        c = self.doublecmd()
        c.add("application", depends="doublecmd-qt")
        c.add("i386-doublecmd-qt", depends="doublecmd-common")
        for wanted in (["doublecmd-common", "doublecmd-qt"], ["doublecmd-qt", "doublecmd-common"],
                       ["doublecmd-qt"], ["doublecmd-common", "application"]):
            with self.subTest(wanted=wanted):
                chosen, needs, _ = resolve.resolve(c, wanted)
                self.assertIn("doublecmd-qt", chosen)
                self.assertNotIn("doublecmd-gtk", chosen)
                self.assertEqual(needs["doublecmd-common"], ["doublecmd-qt"])
        chosen, needs, _ = resolve.resolve(c, ["i386-doublecmd-qt"])
        self.assertEqual(set(chosen), {"doublecmd-common", "i386-doublecmd-qt"})
        self.assertEqual(needs["doublecmd-common"], ["i386-doublecmd-qt"])

    def test_missing_preferred_backend_and_menu_without_backend(self):
        c = self.doublecmd()
        del c.records["doublecmd-gtk"]
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-qt"})
        self.assertEqual(needs["doublecmd-common"], ["doublecmd-qt"])
        del c.records["doublecmd-qt"]
        with self.assertRaises(resolve.Unavailable):
            resolve.resolve(c, ["doublecmd-common"])

    def test_lazarus_menu_matches_version_and_selected_widgetset(self):
        c = Catalogue()
        c.add("lazarus-ide-4.0")
        c.add("lazarus-ide-gtk2-4.0", depends="lazarus-ide-4.0")
        c.add("lazarus-ide-qt5-4.0", depends="lazarus-ide-4.0")
        c.add("lazarus-ide-qt6-3.8")
        for wanted, backend in ((["lazarus-ide-4.0"], "lazarus-ide-gtk2-4.0"),
                                (["lazarus-ide-qt5-4.0"], "lazarus-ide-qt5-4.0"),
                                (["lazarus-ide-4.0", "lazarus-ide-qt5-4.0"], "lazarus-ide-qt5-4.0")):
            with self.subTest(wanted=wanted):
                chosen, needs, _ = resolve.resolve(c, wanted)
                self.assertEqual(set(chosen), {"lazarus-ide-4.0", backend})
                self.assertEqual(needs["lazarus-ide-4.0"], [backend])
        c.add("i386-lazarus-ide-4.0")
        c.add("i386-lazarus-ide-gtk2-4.0", depends="lazarus-ide-4.0")
        chosen, needs, _ = resolve.resolve(c, ["i386-lazarus-ide-4.0"])
        self.assertEqual(set(chosen), {"i386-lazarus-ide-4.0", "i386-lazarus-ide-gtk2-4.0"})
        self.assertEqual(needs["i386-lazarus-ide-4.0"], ["i386-lazarus-ide-gtk2-4.0"])

    def test_unrelated_menu_and_yakuake_are_unchanged(self):
        c = self.doublecmd()
        c.add("yakuake", depends="konsole-kpart")
        c.add("konsole-kpart")
        c.add("konsole", depends="konsole-kpart")
        c.add("unrelated-data")
        c.add("unrelated-gtk")
        chosen, needs, _ = resolve.resolve(c, ["yakuake", "unrelated-data"])
        self.assertEqual(set(chosen), {"yakuake", "konsole-kpart", "unrelated-data"})
        self.assertEqual(needs["yakuake"], ["konsole-kpart"])
        self.assertEqual(needs["unrelated-data"], [])


if __name__ == "__main__":
    unittest.main()
