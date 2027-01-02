"""Keep the concrete facts in docs/ARCHITECTURE.md true to the code."""
import ast
import inspect
import posixpath
import re
import shlex
import sys
from pathlib import Path
import unittest

TOP = Path(__file__).resolve().parents[2]
DOC = TOP / "docs/ARCHITECTURE.md"
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


def doc():
    return DOC.read_text()


def recipe_example(text):
    match = re.search(r"```sh\n(.*?)```", text, re.S)
    if not match:
        raise AssertionError("the annotated recipe example is missing")
    return match.group(1)


def scalar(example, key):
    match = re.search(r"(?m)^" + re.escape(key) + r"=(.*)$", example)
    if not match:
        raise AssertionError(f"the example has no {key}")
    words = shlex.split(match.group(1), comments=True)
    return words[0] if words else ""


def array(example, key):
    match = re.search(r"(?<![A-Za-z0-9_])" + re.escape(key) + r"=\(([^)]*)\)", example, re.S)
    if not match:
        raise AssertionError(f"the example has no {key}")
    return shlex.split(match.group(1), comments=True)


class ArchitectureDoc(unittest.TestCase):
    def test_annotated_zlib_recipe_metadata_matches_the_recipe(self):
        example = recipe_example(doc())
        actual = andesite.Recipe("zlib")
        for key in ("name", "version", "release", "url", "license"):
            with self.subTest(key=key):
                self.assertEqual(scalar(example, key), actual.vars[key])
        version = scalar(example, "version")
        doc_sources = [s.replace("$version", version).replace("${version}", version)
                       for s in array(example, "sources")]
        self.assertEqual(doc_sources, actual.vars["sources"])
        for key in ("sha256", "depends", "makedepends", "provides", "conflicts",
                    "replaces", "conffiles", "options"):
            with self.subTest(key=key):
                self.assertEqual(array(example, key), actual.vars[key])

    def test_documented_options_are_the_lint_options(self):
        example = recipe_example(doc())
        match = re.search(r"(?m)^options=\(\)\s*#\s*([^\n]+)$", example)
        self.assertIsNotNone(match, "the example does not list the recipe options")
        documented = set(match.group(1).split(" (", 1)[0].split(", "))
        tree = ast.parse((TOP / "tools/lint").read_text())
        values = [node.value for node in tree.body
                  if isinstance(node, ast.Assign)
                  and any(isinstance(t, ast.Name) and t.id == "OPTIONS" for t in node.targets)]
        self.assertEqual(len(values), 1, "tools/lint must define one OPTIONS set")
        self.assertEqual(documented, ast.literal_eval(values[0]))

    def test_documented_metapackages_are_the_real_metapackages(self):
        match = re.search(r"\*\*Metapackages\*\*[^\n]*(?:\n[^\n]+)*", doc())
        self.assertIsNotNone(match, "the metapackages paragraph is missing")
        mentioned = set(re.findall(r"`([^`]+)`", match.group(0).split(":", 1)[1]))
        candidates = []
        for recipe in sorted((TOP / "packages").glob("*/recipe.sh")):
            text = recipe.read_text()
            if not re.search(r"(?m)^\s*(?:function\s+)?package(?:_[A-Za-z0-9_]+)?\s*\(\s*\)", text):
                candidates.append(recipe.parent.name)
        actual = {name for name in candidates if andesite.Recipe(name).is_meta}
        self.assertEqual(mentioned, actual)

    def test_archive_filename_example_and_sanitization(self):
        text = doc()
        flat = " ".join(text.split())
        match = re.search(
            r"`font-noto-emoji` version `([^`]+)` release `([^`]+)` on "
            r"`x86_64` is stored as `([^`]+)`", flat)
        self.assertIsNotNone(match, "the archive filename example is missing")
        version, release, stored = match.groups()
        recipe = andesite.Recipe("font-noto-emoji")
        self.assertEqual(version, recipe.vars["version"])
        self.assertEqual(release, recipe.vars["release"])
        self.assertEqual(stored, andesite.package_file(recipe.name, recipe.fullversion, "x86_64"))
        self.assertIn("`[A-Za-z0-9._-]`", text)
        self.assertEqual(andesite.package_file("a+b", "1.0~rc+1-2", "x86_64"),
                         "a_b-1.0_rc_1-2.x86_64.qpk")

    def test_merged_usr_symlinks_match_andesite_base(self):
        match = re.search(r"Merged `/usr`:(.*?)Packages install", doc(), re.S)
        self.assertIsNotNone(match, "the merged /usr paragraph is missing")
        flat = " ".join(match.group(1).split())
        documented = {}
        for group in flat.split(";"):
            group = group.strip().rstrip(".")
            part = re.match(r"((?:`/[^`]+`(?:, )?)+) -> `(/[^`]+)`", group)
            self.assertIsNotNone(part, f"cannot read merged symlink group: {group!r}")
            for source in re.findall(r"`(/[^`]+)`", part.group(1)):
                documented[source] = part.group(2)
        expected = {"/" + name: "/" + real for name, real in andesite.MERGED}
        self.assertEqual(documented, expected)

        base = (TOP / "packages/andesite-base/recipe.sh").read_text()
        links = {}
        for link in re.finditer(r'ln -s\s+(\S+)\s+"\$PKG([^"]+)"', base):
            target, source = link.group(1).strip('"'), link.group(2)
            resolved = target if target.startswith("/") else posixpath.normpath(
                posixpath.join(posixpath.dirname(source), target))
            links[source] = resolved
        for source, target in documented.items():
            with self.subTest(source=source):
                self.assertEqual(links.get(source), target)

    def test_system_directories_match_recipe_paths(self):
        text = doc()
        for path in ("/usr/lib/modules", "/usr/lib/dinit.d", "/etc/dinit.d",
                     "/etc/dinit.d/*.d"):
            self.assertIn(f"`{path}`", text)
        base = (TOP / "packages/andesite-base/recipe.sh").read_text()
        dirs = re.search(r'install -d "\$PKG"/etc/dinit\.d/\{([^}]+)\}(\.d)', base)
        self.assertIsNotNone(dirs, "andesite-base does not create /etc/dinit.d target dirs")
        for name in dirs.group(1).split(","):
            self.assertRegex(name + dirs.group(2), r"^[a-z]+\.d$")
        init = (TOP / "packages/andesite-init/recipe.sh").read_text()
        self.assertRegex(init, r'install .*"\$PKG/usr/lib/dinit\.d"')
        linux = (TOP / "packages/linux/recipe.sh").read_text()
        self.assertIn("$PKG/usr/lib/modules/$kver", linux)

    def test_qpk_description_matches_packer_members(self):
        text = doc()
        paragraph = re.search(r"A `\.qpk` is(.*?)of every package\.", text, re.S)
        self.assertIsNotNone(paragraph, "the .qpk paragraph is missing")
        description = " ".join(paragraph.group(0).split())
        for member in (".PKGINFO", ".FILES", ".INSTALL"):
            self.assertIn(f"`{member}`", description)
        for field in ("type", "mode", "size", "sha256", "path", "target"):
            self.assertIn(field, description)
        pack = inspect.getsource(andesite.Builder.pack)
        positions = [pack.index(member) for member in (".PKGINFO", ".FILES", ".INSTALL")]
        self.assertEqual(positions, sorted(positions), "packer member order changed")

    def test_tree_lists_existing_paths(self):
        match = re.search(r"## Tree\n\n```\n(.*?)\n```", doc(), re.S)
        self.assertIsNotNone(match, "the tree block is missing")
        for line in match.group(1).splitlines():
            if line.startswith((" ", "\t")):
                continue
            token = line.split(None, 1)[0]
            if "<" in token or token == "build/":
                continue
            with self.subTest(path=token):
                self.assertTrue((TOP / token).exists(), f"documented path is missing: {token}")


if __name__ == "__main__":
    unittest.main()
