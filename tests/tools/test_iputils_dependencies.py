"""iputils' unprivileged ping relies on the boot sysctl service in andesite-init."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class IputilsDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
        cls.names = andesite.PackageNames()
        for recipe in cls.recipes.values():
            cls.names.add_recipe(recipe)

    def closure(self, root):
        seen, missing = set(), []

        def visit(dep, by):
            owner = self.names.find(dep)
            if owner is None:
                missing.append((dep, by))
                return
            if owner in seen:
                return
            seen.add(owner)
            for child in self.recipes[owner].depends:
                visit(child, owner)

        for dep in self.recipes[root].depends:
            visit(dep, root)
        return seen, missing

    def test_unprivileged_ping_needs_sysctl_service_from_andesite_init(self):
        recipe = self.recipes["iputils"]
        text = (TOP / "packages/iputils/recipe.sh").read_text()
        self.assertIn("-DNO_SETCAP_OR_SUID=true", text)
        self.assertIn("/usr/lib/sysctl.d/50-ping.conf", text)
        ping_conf = (TOP / "packages/iputils/50-ping.conf").read_text()
        self.assertIn("net.ipv4.ping_group_range = 0 2147483647", ping_conf)
        self.assertIn("andesite-init", recipe.depends)
        closure, missing = self.closure("iputils")
        self.assertEqual(missing, [])
        self.assertIn("andesite-init", closure)
        sysctl_service = (TOP / "packages/andesite-init/services/sysctl").read_text()
        self.assertIn("/usr/lib/andesite/boot/sysctl", sysctl_service)
        self.assertTrue((TOP / "packages/andesite-init/scripts/sysctl").is_file())


if __name__ == "__main__":
    unittest.main()
