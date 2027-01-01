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
        return name == "doublecmd-common"


class Beside(unittest.TestCase):
    def test_doublecmd_menu_brings_one_backend(self):
        c = Catalogue()
        # Debian 13's doublecmd.desktop and launcher are in common. Common
        # only recommends one backend, while each backend depends on common.
        c.add("doublecmd-common", shared=True)
        c.add("doublecmd-gtk", depends="doublecmd-common")
        c.add("doublecmd-qt", depends="doublecmd-common")
        chosen, needs, _ = resolve.resolve(c, ["doublecmd-common"])
        self.assertEqual(set(chosen), {"doublecmd-common", "doublecmd-gtk"})
        self.assertIn("doublecmd-gtk", needs["doublecmd-common"])


if __name__ == "__main__":
    unittest.main()
