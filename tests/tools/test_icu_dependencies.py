"""icu ships /usr/bin/icu-config, a /bin/sh script using coreutils and sed."""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def dependency_packages(deps, known):
    packages = set()
    for dep in deps:
        m = andesite.DEP_RE.fullmatch(dep)
        if not m:
            continue
        name, op, version = m.groups()
        if name in known.packages:
            have = known.packages[name][0]
            if not op or andesite.vercmp_op(have, op, version):
                packages.add(name)
                continue
        possible = [p for p, provided in known.providers.get(name, ())
                    if not op or (provided is not None and andesite.vercmp_op(provided, op, version))]
        if possible:
            packages.add(min(possible))
    return packages


class IcuDependencies(unittest.TestCase):
    def test_direct_runtime_dependencies(self):
        recipe = andesite.Recipe("icu")
        for dep in ("bash", "coreutils", "sed"):
            self.assertIn(dep, recipe.depends)

    def test_dependency_closure_has_shell_and_tools(self):
        recipes = {}
        known = andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)

        closure, todo = set(), ["icu"]
        while todo:
            package = todo.pop()
            if package in closure:
                continue
            closure.add(package)
            owner = known.packages[package][1]
            recipe = recipes[owner]
            if package == recipe.name:
                deps = recipe.depends
            else:
                deps = recipe.sub("depends", package)
                if deps is None:
                    deps = [d for d in recipe.depends
                            if not (m := andesite.DEP_RE.fullmatch(d)) or m[1] != package]
            todo.extend(dependency_packages(deps, known))

        shell_providers = {p for p, _ in known.providers.get("sh", ())}
        if "sh" in known.packages:
            shell_providers.add("sh")
        self.assertTrue(shell_providers)
        self.assertTrue(closure & shell_providers,
                        f"icu runtime closure has no shell provider: {sorted(closure)}")
        self.assertIn("coreutils", closure)
        self.assertIn("sed", closure)


if __name__ == "__main__":
    unittest.main()
