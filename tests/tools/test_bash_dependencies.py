"""Preserve bashbug tools on supported systems without cycling shell dependencies."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# bashbug uses these commands. Grep is separately supplied by base/base-devel:
# requiring grep from Bash would cycle through grep's own Bash/PCRE2 dependencies.
COMMAND_PACKAGES = {
    "cat": "coreutils",
    "chmod": "coreutils",
    "cp": "coreutils",
    "mkdir": "coreutils",
    "rm": "coreutils",
    "cmp": "diffutils",
    "sed": "sed",
}


def load_recipes():
    known = andesite.PackageNames()
    recipes = {}
    for name in andesite.all_recipes():
        recipe = andesite.Recipe(name)
        known.add_recipe(recipe)
        recipes[name] = recipe
    return known, recipes


def resolve(known, dep):
    """Return the package selected for a dependency, as the package index does."""
    match = andesite.DEP_RE.fullmatch(dep)
    if not match:
        return []
    name, op, version = match.groups()
    if name in known.packages:
        have, _owner = known.packages[name]
        if not op or andesite.vercmp_op(have, op, version):
            return [name]
    possible = [
        package for package, declared in known.providers.get(name, ())
        if not op or (declared is not None and andesite.vercmp_op(declared, op, version))
    ]
    return [min(possible)] if possible else []


def dependencies(package, known, recipes):
    owner = known.packages[package][1]
    recipe = recipes[owner]
    if package == recipe.name:
        deps = list(recipe.depends)
    else:
        subdeps = recipe.sub("depends", package)
        deps = list(subdeps) if subdeps is not None else [
            dep for dep in recipe.depends
            if andesite.DEP_RE.fullmatch(dep) and andesite.DEP_RE.fullmatch(dep)[1] != package
        ]
    for dep in deps:
        packages = resolve(known, dep)
        if not packages:
            raise AssertionError(f"{package}: unresolved dependency {dep}")
        yield from packages


def dependency_closure(root, known, recipes):
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
        todo.extend(dependencies(package, known, recipes))
    return seen


class BashDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("bash", cls.known, cls.recipes)

    def test_bash_has_noncyclic_bashbug_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_supported_systems_supply_grep_for_bashbug(self):
        # Ordinary systems and build roots still have the full helper tool set.
        for profile in ("base", "base-devel"):
            with self.subTest(profile=profile):
                self.assertIn("grep", dependency_closure(profile, self.known, self.recipes))

    def test_shell_runtime_dependencies_do_not_cycle(self):
        done, active = set(), []

        def visit(package):
            self.assertNotIn(package, active,
                             "dependency cycle: " + " -> ".join(active + [package]))
            if package in done:
                return
            active.append(package)
            for dep in dependencies(package, self.known, self.recipes):
                visit(dep)
            active.pop()
            done.add(package)

        for package in ("bash", "grep", "pcre2", "xz"):
            visit(package)


if __name__ == "__main__":
    unittest.main()
