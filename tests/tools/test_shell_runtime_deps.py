"""The shell's Administrator terminal and graphical installer need doas at runtime."""
from pathlib import Path
import sys
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class ShellRuntimeDeps(unittest.TestCase):
    def test_shell_dependency_closure_includes_doas(self):
        recipes = {}
        names = andesite.PackageNames()
        for name in andesite.all_recipes():
            recipe = andesite.Recipe(name)
            recipes[name] = recipe
            names.add_recipe(recipe)

        todo = ["andesite-shell"]
        seen = set()
        while todo:
            match = andesite.DEP_RE.fullmatch(todo.pop())
            if not match:
                continue
            owner = names.find(match[1])
            if owner is None or owner in seen:
                continue
            seen.add(owner)
            recipe = recipes[owner]
            deps = list(recipe.depends)
            for sub in recipe.subpackages:
                deps += recipe.sub("depends", sub) or []
            todo += [m[1] for d in deps if (m := andesite.DEP_RE.fullmatch(d))]

        self.assertTrue("doas" in seen, "andesite-shell does not install doas for its runtime calls")

    def test_runtime_actions_still_call_doas(self):
        desktop = (TOP / "src/shell/data/applications/org.andesite.Terminal.desktop").read_text()
        root_action = desktop.partition("[Desktop Action root]")[2]
        self.assertRegex(root_action, r"(?m)^Exec=andesite-session terminal doas -s$")

        installer = (TOP / "src/shell/setup/installer.c").read_text()
        self.assertRegex(installer, r'"doas",\s*"-n"')


if __name__ == "__main__":
    unittest.main()
