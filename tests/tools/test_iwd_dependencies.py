"""iwd leaves address assignment to dhcpcd, so dhcpcd must be installed with it."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class IwdDependencies(unittest.TestCase):
    def test_iwd_closure_includes_dhcpcd(self):
        recipes = {}
        names = andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            names.add_recipe(recipe)

        todo = ["iwd"]
        seen = set()
        while todo:
            match = andesite.DEP_RE.fullmatch(todo.pop())
            if not match:
                continue
            owner = names.find(match[1])
            if owner is None or owner in seen:
                continue
            seen.add(owner)
            recipe = recipes[owner]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            todo += [m[1] for d in deps if (m := andesite.DEP_RE.fullmatch(d))]

        self.assertTrue("dhcpcd" in seen, "iwd does not install the dhcpcd that its configuration relies on")

    def test_iwd_leaves_network_configuration_to_dhcpcd(self):
        config = (TOP / "packages/iwd/main.conf").read_text()
        self.assertRegex(config, r"(?m)^EnableNetworkConfiguration=false$")
        self.assertIn("dhcpcd assigns the addresses", config)


if __name__ == "__main__":
    unittest.main()
