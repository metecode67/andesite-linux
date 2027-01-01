"""Git's installed shell commands need a POSIX shell, coreutils, grep and sed."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"

sys.path.insert(0, str(TOP / "tools" / "lib"))
import andesite  # noqa: E402

# Git 2.98.0 installs these as SCRIPT_SH (plus git-sh-setup and git-sh-i18n):
# git-submodule, git-mergetool, git-filter-branch, git-difftool--helper,
# git-merge-octopus, git-merge-one-file, git-merge-resolve, git-quiltimport,
# git-request-pull and git-web--browse. They start with /bin/sh and run these
# utilities directly.
COMMAND_PACKAGES = {
    "sh": "bash",
    "basename": "coreutils",
    "cat": "coreutils",
    "cp": "coreutils",
    "cut": "coreutils",
    "date": "coreutils",
    "dirname": "coreutils",
    "expr": "coreutils",
    "mkdir": "coreutils",
    "mktemp": "coreutils",
    "mv": "coreutils",
    "rm": "coreutils",
    "rmdir": "coreutils",
    "sort": "coreutils",
    "tr": "coreutils",
    "uname": "coreutils",
    "wc": "coreutils",
    "grep": "grep",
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


def dependency_closure(root, known, recipes):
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


class GitDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure = dependency_closure("git", cls.known, cls.recipes)

    def test_shell_commands_have_their_runtime_tools(self):
        self.assertEqual(self.known.find("sh"), "bash")
        for command, package in sorted(COMMAND_PACKAGES.items()):
            with self.subTest(command=command, package=package):
                self.assertIn(package, self.known.packages)
                self.assertIn(package, self.closure)

    def test_runtime_packages_are_direct_dependencies(self):
        direct = {
            andesite.DEP_RE.fullmatch(dep)[1] for dep in self.recipes["git"].depends
            if andesite.DEP_RE.fullmatch(dep)
        }
        self.assertLessEqual({"bash", "coreutils", "grep", "sed"}, direct)


if __name__ == "__main__":
    unittest.main()
