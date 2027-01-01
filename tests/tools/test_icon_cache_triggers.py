"""GTK4's icon-cache triggers must cover both hicolor and Adwaita themes."""
from pathlib import Path
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/gtk4"


def settings(path):
    values = {}
    for line in path.read_text().splitlines():
        if " = " not in line or line.startswith("#"):
            continue
        key, value = line.split(" = ", 1)
        values.setdefault(key, []).append(value)
    return values


class IconCacheTriggers(unittest.TestCase):
    def test_triggers_update_hicolor_and_adwaita(self):
        for trigger, directory, theme in (
            ("icon-cache.trigger", "usr/share/icons/hicolor/", "hicolor"),
            ("adwaita-icon-cache.trigger", "usr/share/icons/Adwaita/", "Adwaita"),
        ):
            with self.subTest(trigger=trigger):
                values = settings(PACKAGE / trigger)
                self.assertIn(directory, values.get("path", []))
                self.assertIn(
                    f"/usr/bin/gtk4-update-icon-cache -q -t -f /usr/share/icons/{theme}",
                    values.get("run", []),
                )

    def test_recipe_installs_both_triggers(self):
        recipe = (PACKAGE / "recipe.sh").read_text()
        for name in ("icon-cache", "adwaita-icon-cache"):
            self.assertIn(f'"$RECIPE/{name}.trigger"', recipe)
            self.assertIn(f'"$PKG/usr/lib/quarry/triggers/{name}"', recipe)


if __name__ == "__main__":
    unittest.main()
