"""Sway runs exec commands through /bin/sh, so a shell must be installed with it."""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def dep_name(spec):
    match = andesite.DEP_RE.fullmatch(spec)
    return match[1] if match else None


class SwayDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
        cls.providers = {}
        for name, recipe in cls.recipes.items():
            provides = list(recipe.vars["provides"])
            for sub in recipe.subpackages:
                provides += recipe.sub("provides", sub) or []
            for spec in provides:
                capability = dep_name(spec)
                if capability:
                    cls.providers.setdefault(capability, set()).add(name)

    def owners(self, name):
        if name in self.recipes:
            return {name}
        return self.providers.get(name, set())

    def runtime_dependencies(self, recipe):
        specs = list(recipe.depends)
        for sub in recipe.subpackages:
            specs += recipe.sub("depends", sub) or []
        owners = set()
        for spec in specs:
            name = dep_name(spec)
            if name:
                owners.update(self.owners(name))
        return owners

    def dependency_closure(self, root):
        seen, todo = set(), [root]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            recipe = self.recipes.get(name)
            if recipe:
                todo.extend(self.runtime_dependencies(recipe))
        return seen

    def test_shell_provider_is_a_direct_runtime_dependency(self):
        sway = self.recipes["sway"]
        direct = self.runtime_dependencies(sway)
        shell_providers = self.providers.get("sh", set())
        self.assertTrue(shell_providers)
        self.assertTrue(direct & shell_providers,
                        "sway must directly depend on a package providing sh")

    def test_shell_provider_is_in_the_dependency_closure(self):
        closure = self.dependency_closure("sway")
        self.assertIn("bash", closure)
        self.assertIn("bash", self.providers.get("sh", set()))
        self.assertTrue(closure & self.providers["sh"])


if __name__ == "__main__":
    unittest.main()
