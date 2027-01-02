"""Check gnupg declares the shell tools used by its installed helper scripts.

Upstream 2.4.8 tools/Makefile.am installs sbin_SCRIPTS = addgnupghome
applygnupgdefaults unconditionally, with configure's --sbindir=/usr/bin
putting them in /usr/bin.  Both start with #!/bin/sh: addgnupghome runs awk
and find, applygnupgdefaults runs grep and su, and both use coreutils
cat/chown/chgrp/cp/id/mkdir/mktemp/rm/tail/wc.  su is in shadow, not
util-linux.
"""
import sys
import tempfile
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "gawk", "findutils", "grep", "shadow")

sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def load_recipes():
    known = andesite.PackageNames()
    recipes = {}
    for name in andesite.all_recipes():
        recipe = andesite.Recipe(name)
        known.add_recipe(recipe)
        recipes[name] = recipe
    return known, recipes


def runtime_closure(recipes, root):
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
                    # dependencies while honoring an explicit empty override.
                    deps = [dep for dep in recipe.depends
                            if andesite.DEP_RE.match(dep)[1] != package]
                provides = recipe.sub("provides", package) or []
            fields = [f"name = {package}", f"version = {recipe.fullversion}"]
            fields += [f"depend = {dep}" for dep in deps]
            fields += [f"provide = {provide}" for provide in provides]
            records.append("\n".join(fields))

    # Exercise the real repository resolver on a private metadata-only
    # index, so split outputs and virtual providers are modeled accurately.
    with tempfile.TemporaryDirectory(prefix="gnupg-dependency-index-") as tmp:
        db = Path(tmp) / "andesite.db"
        db.write_text("\n\n".join(records) + "\n", encoding="utf-8")
        seen, unresolved = andesite.Index(db).closure([root])
    return seen, unresolved


class GnupgDependencies(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.known, cls.recipes = load_recipes()
        cls.closure, cls.unresolved = runtime_closure(cls.recipes, "gnupg")

    def test_runtime_dependency_closure_contains_helper_tools(self):
        self.assertEqual(self.unresolved, [])
        missing = [package for package in REQUIRED if package not in self.closure]
        self.assertEqual(missing, [], f"gnupg runtime closure is missing {missing}")

    def test_recipe_declares_helper_tools_directly(self):
        direct = {
            match[1]
            for dep in self.recipes["gnupg"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing, [], f"gnupg depends is missing {missing}")

    def test_awk_and_sh_providers(self):
        self.assertEqual(self.known.find("awk"), "gawk")
        self.assertEqual(self.known.find("sh"), "bash")
        self.assertIn("awk", self.recipes["gawk"].vars["provides"])
        self.assertIn("sh", self.recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
