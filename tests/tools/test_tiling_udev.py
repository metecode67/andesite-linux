"""Only one package should install the backlight udev rule."""
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]


class TilingUdev(unittest.TestCase):
    def test_backlight_rule_is_shipped_once(self):
        tiling_rule = TOP / "packages/desktop-tiling/share/90-backlight.rules"
        tiling_recipe = (TOP / "packages/desktop-tiling/recipe.sh").read_text()
        eudev_rule = (TOP / "packages/eudev/80-andesite.rules").read_text()
        self.assertFalse(tiling_rule.exists(), "desktop-tiling ships a duplicate backlight udev rule")
        self.assertNotIn("90-backlight.rules", tiling_recipe)
        self.assertIn('SUBSYSTEM=="backlight"', eudev_rule)
        self.assertIn("/usr/bin/chgrp video /sys/class/backlight/%k/brightness", eudev_rule)
        self.assertIn("/usr/bin/chmod g+w /sys/class/backlight/%k/brightness", eudev_rule)


if __name__ == "__main__":
    unittest.main()
