"""Check that rsync declares the runtime tools its installed rsync-ssl script uses.

Upstream rsync 3.5.3 Makefile.in installs /usr/bin/rsync-ssl unconditionally
(`$(INSTALLCMD) -m 755 $(srcdir)/rsync-ssl $(DESTDIR)$(bindir)`). rsync-ssl
starts with #!/usr/bin/env bash, so it needs bash for the script (which also
provides sh) and coreutils for env. It execs rsync from the same package and
uses openssl by default, which is already a direct dependency.
"""
from pathlib import Path
import sys
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "openssl")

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


class RsyncDependencies(unittest.TestCase):
    def test_rsync_ssl_runtime_dependencies_are_declared(self):
        known, recipes = load_recipes()
        seen, todo = set(), ["rsync"]
        while todo:
            name = todo.pop()
            if name in seen:
                continue
            seen.add(name)
            recipe = recipes[name]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            for dep in deps:
                owner = known.find(dep)
                if owner is not None:
                    todo.append(owner)

        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"rsync runtime closure is missing {missing}")

        direct = {
            match[1]
            for dep in recipes["rsync"].depends
            if (match := andesite.DEP_RE.fullmatch(dep))
        }
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"rsync depends is missing {missing_direct}")
        self.assertIn("sh", recipes["bash"].vars["provides"])


if __name__ == "__main__":
    unittest.main()
