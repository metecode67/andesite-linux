"""The eudev recipe license must cover the licenses of all shipped programs and libraries."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class EudevLicense(unittest.TestCase):
    def test_recipe_license_covers_gpl2_only_gpl2_or_later_and_lgpl21(self):
        recipe = andesite.Recipe("eudev")
        terms = {term.strip() for term in recipe.license.split("AND")}
        self.assertEqual(terms, {"GPL-2.0-only", "GPL-2.0-or-later", "LGPL-2.1-or-later"})


if __name__ == "__main__":
    unittest.main()
