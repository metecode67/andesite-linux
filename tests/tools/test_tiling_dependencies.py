"""Check that desktop-tiling declares the runtime commands its helpers use."""
from pathlib import Path
import re
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]


class TilingDependencies(unittest.TestCase):
    def test_power_menu_doas_is_in_dependency_closure(self):
        power = (TOP / "packages/desktop-tiling/bin/desktop-power").read_text()
        self.assertIn("doas -n", power)

        sys.path.insert(0, str(TOP / "tools"))
        from lib import andesite

        names = set(andesite.all_recipes())
        seen = set()
        todo = ["desktop-tiling"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            for dep in andesite.Recipe(name).depends:
                dep_name = re.split(r"[<>=]", dep, 1)[0]
                if dep_name in names:
                    todo.append(dep_name)
        self.assertIn("doas", seen)


if __name__ == "__main__":
    unittest.main()
