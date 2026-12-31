"""Exercise recipe lint checks on small local recipes."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]


class Lint(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.packages = Path(tmp.name) / "packages"
        self.build = Path(tmp.name) / "build"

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
        result = subprocess.run([TOP / "tools/lint", *names], text=True, capture_output=True,
                                env=env, cwd=TOP, timeout=10)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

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


if __name__ == "__main__":
    unittest.main()
