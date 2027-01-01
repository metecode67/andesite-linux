"""swayidle runs timeout and resume commands through /bin/sh at runtime."""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class SwayidleDependencies(unittest.TestCase):
    def test_shell_provider_is_in_runtime_dependency_closure(self):
        recipes = {}
        known = andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)

        closure, todo = set(), ["swayidle"]
        while todo:
            owner = known.find(todo.pop())
            if not owner or owner in closure:
                continue
            closure.add(owner)
            recipe = recipes[owner]
            todo.extend(recipe.depends)
            for sub in recipe.subpackages:
                todo.extend(recipe.sub("depends", sub) or [])

        shell_providers = {known.packages[p][1] for p, _ in known.providers.get("sh", ())}
        if "sh" in known.packages:
            shell_providers.add(known.packages["sh"][1])
        self.assertTrue(shell_providers)
        self.assertTrue(closure & shell_providers,
                        f"swayidle runtime closure has no shell provider: {sorted(closure)}")


if __name__ == "__main__":
    unittest.main()
