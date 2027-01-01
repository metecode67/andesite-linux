"""Check that libtool declares the runtime tools its installed scripts use.

Upstream installs /usr/bin/libtool, libtool-next-version and libtoolize as
shell scripts (libtoolize.in starts with a /bin/sh shebang). They run sed,
grep, cp/mv/rm/mkdir/mktemp/expr/tr/sort/cat, diff in sed/grep probes, find
in the Darwin archive branch, and ar/nm/ranlib/strip/objdump from binutils.
So bash, coreutils, grep, sed, diffutils, findutils and binutils are needed
at runtime.
"""
from pathlib import Path
import sys
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "grep", "sed", "diffutils", "findutils", "binutils")

sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def load_recipes():
    recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
    known = andesite.PackageNames()
    for recipe in recipes.values():
        known.add_recipe(recipe)
    return known, recipes


class LibtoolDependencies(unittest.TestCase):
    def test_installed_tools_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        records = []
        for recipe in recipes.values():
            for package in [recipe.name] + recipe.subpackages:
                if package == recipe.name:
                    deps = recipe.depends
                    provides = recipe.vars["provides"]
                else:
                    deps = recipe.sub("depends", package)
                    if deps is None:
                        # Match the package builder's default split-output
                        # dependencies, while respecting even an empty override.
                        deps = [dep for dep in recipe.depends
                                if andesite.DEP_RE.match(dep)[1] != package]
                    provides = recipe.sub("provides", package) or []
                fields = [f"name = {package}", f"version = {recipe.fullversion}"]
                fields += [f"depend = {dep}" for dep in deps]
                fields += [f"provide = {provide}" for provide in provides]
                records.append("\n".join(fields))

        # Resolve package outputs, not recipe owners (gcc-libs is not gcc).
        with tempfile.TemporaryDirectory(prefix="libtool-dependency-index-") as tmp:
            db = Path(tmp) / "andesite.db"
            db.write_text("\n\n".join(records) + "\n", encoding="utf-8")
            seen, unresolved = andesite.Index(db).closure(["libtool"])
        self.assertEqual(unresolved, [])
        self.assertIn("gcc-libs", seen)
        self.assertNotIn("gcc", seen)
        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"libtool runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["libtool"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"libtool depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
