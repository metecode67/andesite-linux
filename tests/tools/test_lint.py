"""Exercise recipe lint checks on small local recipes."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]


class Lint(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.packages = self.root / "packages"
        self.build = self.root / "build"
        for path in ("tools/lint", "tools/lib/andesite.py"):
            dest = self.root / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(TOP / path, dest)
        (self.root / "distro.conf").write_text(
            "DISTRO_VERSION=1.0\nDISTRO_TARGET=x86_64-linux-musl\n")

    def recipe(self, name, body="", files=None, license="MIT"):
        directory = self.packages / name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "recipe.sh").write_text(
            f"name={name}\nversion=1\nrelease=1\nsummary=Example\n"
            f"url=https://example.org/\nlicense={license}\n{body}\n")
        for fn, text in (files or {}).items():
            path = directory / fn
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)

    def lint(self, *names, status=0):
        env = dict(os.environ, ANDESITE_PACKAGES=str(self.packages), ANDESITE_BUILD=str(self.build))
        result = subprocess.run([self.root / "tools/lint", *names], text=True, capture_output=True,
                                env=env, cwd=self.root, timeout=10)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def test_build_cycle_can_require_a_runtime_dependency_at_build_time(self):
        self.recipe("pager", "depends=(terminal helper)\nmakedepends=(terminal helper)")
        self.recipe("helper")
        self.recipe("terminal", "depends=(compiler-libs)")
        self.recipe("compiler", "subpackages=(compiler-libs)\ndepends=(compressor)")
        self.recipe("compressor", "depends=(pager)")
        out = self.lint("pager")
        self.assertNotIn("terminal is in both", out)
        self.assertIn("helper is in both depends and makedepends", out)

    def test_placeholder_checksum_is_an_error(self):
        # espeak-ng shipped an all-zero checksum until c99f126.
        source = 'sources=("https://example.org/app-1.tar.gz")\npackage() { :; }\n'
        for checksum in ("0" * 64, "content:" + "0" * 64):
            with self.subTest(checksum=checksum[:12]):
                self.recipe("app", source + f'sha256=("{checksum}")\n')
                self.assertIn("placeholder sha256", self.lint("app", status=1))
        self.recipe("app", source + f'sha256=("{"1" * 64}")\n')
        self.lint("app")

    def test_conflicting_remote_source_names_are_errors(self):
        def remote(name, checksum, local_name="shared-1.tar.gz"):
            self.recipe(name, f'sources=("{local_name}::https://example.org/{name}/archive.tar.gz")\n'
                        f'sha256=("{checksum}")\npackage() {{ :; }}')

        remote("one", "a" * 64)
        # Different upstream URLs may really provide the same archive.
        remote("two", "a" * 64)
        self.lint()
        remote("two", "b" * 64)
        out = self.lint("one", status=1)
        self.assertIn("shared-1.tar.gz", out)
        self.assertIn("different checksums", out)
        self.assertIn("two", out)
        self.assertIn("one", self.lint("two", status=1))
        self.assertIn("2 errors", self.lint(status=1))

        # Explicitly distinct cache names solve the conflict.
        remote("two", "b" * 64, "two-1.tar.gz")
        self.recipe("local", "sources=(shared-1.tar.gz)\npackage() { :; }",
                    {"shared-1.tar.gz": "local to this recipe"})
        self.lint()

    def test_conflicting_remote_source_names_within_one_recipe(self):
        self.recipe("app", 'sources=("https://example.org/a/shared-1.tar.gz" '
                    '"https://example.org/b/shared-1.tar.gz")\n'
                    f'sha256=("{"a" * 64}" "{"b" * 64}")\npackage() {{ :; }}')
        self.assertIn("shared-1.tar.gz", self.lint("app", status=1))

    def test_license_identifiers_are_checked_against_spdx(self):
        # tzdata used the non-SPDX name Public-Domain until 0a674b5.
        self.recipe("app", license='"Public-Domain AND BSD-3-Clause"')
        out = self.lint("app", status=1)
        self.assertIn("unknown SPDX license identifier 'Public-Domain'", out)
        self.recipe("app", license='"GPL-2.0-only WITH Made-Up-exception"')
        out = self.lint("app", status=1)
        self.assertIn("unknown SPDX exception 'Made-Up-exception'", out)
        self.recipe("app", license='"GPL-3.0-only WITH GCC-exception-3.1"')
        self.lint("app")
        self.recipe("app", license='"LicenseRef-TZ-Public-Domain AND BSD-3-Clause"')
        self.lint("app")
        self.recipe("app", license='"custom: Public-Domain text"')
        self.lint("app")

    def test_local_shell_scripts_need_their_interpreter(self):
        # ca-certificates named no shell provider until b23e415.
        self.recipe("bash", "provides=(sh)")
        self.recipe("dash", "provides=(sh)")
        self.recipe("base", "depends=(bash)")
        script = "package() { install -Dm755 run \"$PKG/usr/bin/run\"; }\n"
        self.recipe("sh-app", "sources=(run)\n" + script, {"run": "#!/bin/sh -e\nexit 0\n"})
        self.assertIn("no shell dependency", self.lint("sh-app", status=1))
        self.recipe("sh-app", "sources=(run)\ndepends=(base)\n" + script)
        self.lint("sh-app")
        self.recipe("bash-app", "sources=(run)\ndepends=(dash)\n" + script,
                    {"run": "#!/usr/bin/env bash\nexit 0\n"})
        self.assertIn("does not depend on bash", self.lint("bash-app", status=1))
        self.recipe("bash-app", "sources=(run)\ndepends=(bash)\n" + script)
        self.lint("bash-app")
        # The libc recipe ships ldconfig as a shell script but cannot depend on a shell.
        self.recipe("musl", "provides=(libc)\nsources=(ldconfig)\n" + script,
                    {"ldconfig": "#!/bin/sh\nexit 0\n"})
        self.lint("musl")

    def test_subpackage_dependencies_do_not_satisfy_main_scripts(self):
        self.recipe("bash", "provides=(sh)")
        script = "sources=(run)\npackage() { :; }\npackage_sh_app_data() { :; }\n"
        self.recipe("sh-app", "subpackages=(sh-app-data)\ndepends_sh_app_data=(bash)\n" + script,
                    {"run": "#!/bin/sh -e\nexit 0\n"})
        self.assertIn("no shell dependency", self.lint("sh-app", status=1))

        # The main package's own dependency is still enough.
        self.recipe("sh-app", "subpackages=(sh-app-data)\ndepends=(bash)\n"
                    "depends_sh_app_data=(bash)\n" + script, {"run": "#!/bin/sh -e\nexit 0\n"})
        self.lint("sh-app")

        # Depending on the subpackage brings its closure into the main package.
        self.recipe("sh-app", "subpackages=(sh-app-data)\ndepends=(sh-app-data)\n"
                    "depends_sh_app_data=(bash)\n" + script, {"run": "#!/bin/sh -e\nexit 0\n"})
        self.lint("sh-app")

    def test_tree_sources_are_inspected(self):
        self.recipe("bash", "provides=(sh)")
        for path, text in {
            "src/fixture/run": "#!/bin/sh -e\nexit 0\n",
            "src/fixture/bin/bash-run": "#!/usr/bin/env bash\nexit 0\n",
            "src/fixture/readme.txt": "not a script\n",
        }.items():
            path = self.root / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        package = "package() { :; }\n"

        self.recipe("tree-file", 'sources=("tree::src/fixture/run")\n' + package)
        self.assertIn("src/fixture/run: script runs with /bin/sh", self.lint("tree-file", status=1))
        self.recipe("tree-file", 'sources=("tree::src/fixture/run")\ndepends=(bash)\n' + package)
        self.lint("tree-file")

        self.recipe("tree-dir", 'sources=("tree::src/fixture")\n' + package)
        out = self.lint("tree-dir", status=1)
        self.assertIn("src/fixture/run: script runs with /bin/sh", out)
        self.assertIn("src/fixture/bin/bash-run: script runs with /bin/bash", out)
        self.recipe("tree-dir", 'sources=("tree::src/fixture")\ndepends=(bash)\n' + package)
        self.lint("tree-dir")

    def test_large_file_warning_ignores_dangling_symlinks(self):
        self.recipe("app", files={"large.bin": "x" * (512 * 1024 + 1)})
        out = self.lint("app")
        self.assertIn("large.bin is large (512 KiB)", out)
        (self.packages / "app" / "dangling").symlink_to("missing-target")
        out = self.lint("app")
        self.assertIn("large.bin is large (512 KiB)", out)
        self.assertNotIn("dangling", out)

    def test_recipe_is_read_once_per_lint_run(self):
        # Command substitution forces the Bash recipe reader instead of the fast path.
        self.recipe("app", 'parses=$(cat "$RECIPE/parses" 2>/dev/null || echo 0)\n'
                    'echo $((parses + 1)) > "$RECIPE/parses"\n'
                    'package() { :; }')
        self.lint("app")
        self.assertEqual((self.packages / "app" / "parses").read_text().strip(), "1")


if __name__ == "__main__":
    unittest.main()
