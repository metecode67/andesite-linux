"""The splash service command must be installed by andesite-splash's dependencies."""
from pathlib import Path
import re
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"
SERVICE = PACKAGES / "andesite-splash/splash"
INIT = PACKAGES / "andesite-init"
COMMAND = "/usr/lib/andesite/boot/splash"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402


def service_commands():
    commands = re.findall(r"^(?:command|stop-command)\s*=\s*(\S+)", SERVICE.read_text(), re.M)
    if not commands:
        raise AssertionError("the splash service has no command")
    return commands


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


def dependency_closure(root):
    known, recipes = load_recipes()
    seen, todo = set(), [root]
    while todo:
        package = todo.pop()
        if package in seen:
            continue
        seen.add(package)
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
            todo.extend(resolve(known, dep))
    return seen


class SplashDependencies(unittest.TestCase):
    def test_service_command_is_shipped_by_andesite_init(self):
        commands = service_commands()
        self.assertEqual(set(commands), {COMMAND})
        self.assertTrue((INIT / "scripts" / Path(COMMAND).name).is_file())
        init_recipe = (INIT / "recipe.sh").read_text()
        self.assertRegex(
            init_recipe,
            r'install\b[^\n]*"\$PKG/usr/lib/andesite/boot"[^\n]*scripts/\*')

    def test_dependency_closure_provides_service_command(self):
        commands = service_commands()
        self.assertEqual(set(commands), {COMMAND})
        closure = dependency_closure("andesite-splash")
        self.assertIn("andesite-init", closure)
        self.assertIn("andesite-base", closure)


if __name__ == "__main__":
    unittest.main()
