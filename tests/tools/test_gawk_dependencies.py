"""Check that gawk declares the runtime tools used by gawkbug."""
import sys
import tempfile
from pathlib import Path
import unittest


TOP = Path(__file__).resolve().parents[2]
REQUIRED = ("bash", "coreutils", "diffutils", "grep", "sed")


class GawkDependencies(unittest.TestCase):
    def test_runtime_dependency_closure_contains_gawkbug_tools(self):
        sys.path.insert(0, str(TOP / "tools/lib"))
        import andesite

        recipes = {name: andesite.Recipe(name) for name in andesite.all_recipes()}
        # Model the declared runtime metadata of each installed output, not
        # the build planner's recipe-owner graph (gcc-libs is not gcc).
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

        # Exercise the real repository resolver on a generated, private
        # metadata-only index; no package builds or installed state are needed.
        with tempfile.TemporaryDirectory(prefix="gawk-dependency-index-") as tmp:
            db = Path(tmp) / "andesite.db"
            db.write_text("\n\n".join(records) + "\n", encoding="utf-8")
            seen, unresolved = andesite.Index(db).closure(["gawk"])
        self.assertEqual(unresolved, [])
        self.assertIn("gcc-libs", seen)
        self.assertNotIn("gcc", seen)
        missing = [package for package in REQUIRED if package not in seen]
        self.assertEqual(missing, [], f"gawk runtime closure is missing {missing}")
        direct = {andesite.DEP_RE.fullmatch(dep)[1] for dep in recipes["gawk"].depends}
        missing_direct = [package for package in REQUIRED if package not in direct]
        self.assertEqual(missing_direct, [], f"gawk depends is missing {missing_direct}")


if __name__ == "__main__":
    unittest.main()
