"""Check that ncurses declares the runtime tools used by ncursesw6-config."""
import sys
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "sed")


def resolve_package(andesite, known, dep):
    name, op, ver = andesite.DEP_RE.fullmatch(dep).groups()
    if name in known.packages:
        have, _owner = known.packages[name]
        if not op or andesite.vercmp_op(have, op, ver):
            return name
    possible = [package for package, provided in known.providers.get(name, ())
                if not op or (provided is not None and andesite.vercmp_op(provided, op, ver))]
    return min(possible) if possible else None


class NcursesDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_config_wrapper_tools(self):
        sys.path.insert(0, str(TOP / "tools/lib"))
        import andesite

        recipes, packages, known = {}, {}, andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            known.add_recipe(recipe)
            packages[recipe.name] = list(recipe.depends)
            for sub in recipe.subpackages:
                packages[sub] = list(recipe.sub("depends", sub) or [])

        seen, todo = set(), ["ncurses"]
        while todo:
            package = todo.pop()
            if package in seen:
                continue
            seen.add(package)
            for dep in packages.get(package, ()):
                target = resolve_package(andesite, known, dep)
                if target:
                    todo.append(target)

        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"ncurses runtime closure is missing {missing}")
        direct = {andesite.DEP_RE.fullmatch(dep)[1] for dep in recipes["ncurses"].depends}
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"ncurses depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"],
                      "bash no longer provides the /bin/sh needed by ncursesw6-config")


if __name__ == "__main__":
    unittest.main()
