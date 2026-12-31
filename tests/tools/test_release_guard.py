"""Check package releases against real committed PR merge trees."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


class ReleaseGuard(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.git("init", "-q", "-b", "main")
        self.git("config", "user.name", "Fixture")
        self.git("config", "user.email", "fixture@example.invalid")
        for path in ("tools/check-releases", "tools/lib/andesite.py"):
            dest = self.root / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(TOP / path, dest)
        self.write("distro.conf", "DISTRO_VERSION=1.0\nDISTRO_TARGET=x86_64-linux-musl\n")
        self.write("src/app/data", "old")
        self.write("src/app/other", "old")
        self.write("src/config", "old")
        self.recipe("app", source="src/app")
        self.recipe("config", source="src/config")
        self.base = self.commit()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.root), *args],
                                       stderr=subprocess.STDOUT, text=True).strip()

    def write(self, path, value):
        dest = self.root / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(value)

    def recipe(self, name, version="1.0", release=7, source=None, extra=""):
        sources = f'sources=("tree::{source}")\n' if source else ""
        self.write(f"packages/{name}/recipe.sh", f"name={name}\nversion={version}\nrelease={release}\n"
                   f"summary=Fixture\nurl=https://example.invalid\nlicense=MIT\n{sources}{extra}\n")

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-qm", "fixture")
        return self.git("rev-parse", "HEAD")

    def guard(self, base=True, status=0):
        args = [sys.executable, "-B", str(self.root / "tools/check-releases")]
        if base:
            args.append(self.base)
        result = subprocess.run(args, cwd=self.root, text=True, capture_output=True,
                                timeout=20)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def test_unrelated_docs_and_untracked_output(self):
        self.write("docs/notes.md", "unrelated")
        self.commit()
        self.write("src/app/untracked", "not in commit")
        self.guard()

    def test_tree_subdirectory_changed_without_release(self):
        self.write("src/app/new/nested/file", "change")
        self.commit()
        self.assertIn("app: 1.0-7 -> 1.0-7", self.guard(status=1))

    def test_single_tree_file_and_recipe_changes(self):
        self.write("src/config", "changed")
        self.recipe("app", source="src/app", extra="depends=(config)")
        self.commit()
        result = self.guard(status=1)
        self.assertIn("config: 1.0-7 -> 1.0-7", result)
        self.assertIn("app: 1.0-7 -> 1.0-7", result)

    def test_upstream_version_reset_and_release_bump(self):
        self.recipe("app", release=8, source="src/app")
        self.recipe("config", version="1.1", release=1, source="src/config")
        self.write("src/app/data", "change")
        self.write("src/config", "change")
        self.commit()
        self.guard()

    def test_equal_release_spellings_and_downgrade(self):
        self.recipe("app", release="07", source="src/app")
        self.recipe("config", release=6, source="src/config")
        self.commit()
        result = self.guard(status=1)
        self.assertIn("app: 1.0-7 -> 1.0-07", result)
        self.assertIn("config: 1.0-7 -> 1.0-6", result)

    def test_new_and_removed_packages(self):
        self.recipe("new", release=1)
        shutil.rmtree(self.root / "packages/config")
        self.commit()
        self.guard()

    def test_shared_source(self):
        self.recipe("second", source="src/app")
        self.base = self.commit()
        self.write("src/app/data", "change")
        self.recipe("app", release=8, source="src/app")
        self.commit()
        result = self.guard(status=1)
        self.assertIn("second: 1.0-7 -> 1.0-7", result)
        self.assertNotIn("app:", result)

    def test_distro_version_expansion(self):
        self.recipe("app", version="$DISTRO_VERSION", source="src/app")
        self.base = self.commit()
        self.write("distro.conf", "DISTRO_VERSION=2.0\nDISTRO_TARGET=x86_64-linux-musl\n")
        self.recipe("app", version="$DISTRO_VERSION", release=1, source="src/app")
        self.commit()
        self.guard()

    def test_reused_bump_on_pr_merge_preview(self):
        # Two branches both bump the same package from 7 to 8, changing
        # separate source files. Git merges the identical recipe edit.
        self.git("checkout", "-qb", "feature")
        self.recipe("app", release=8, source="src/app")
        self.write("src/app/data", "feature change")
        self.commit()
        self.git("checkout", "-q", "main")
        self.recipe("app", release=8, source="src/app")
        self.write("src/app/other", "main change")
        self.commit()
        self.git("merge", "--no-ff", "--no-edit", "feature")
        self.assertIn("app: 1.0-8 -> 1.0-8", self.guard(base=False, status=1))
        # Match actions/checkout's depth-two merge preview in CI.
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        clone = Path(tmp.name) / "merge"
        self.git("clone", "--depth=2", self.root.as_uri(), str(clone))
        self.root = clone
        self.assertIn("app: 1.0-8 -> 1.0-8", self.guard(base=False, status=1))

    def test_merge_preview_required_without_explicit_base(self):
        self.assertIn("expected a PR merge commit", self.guard(base=False, status=1))


if __name__ == "__main__":
    unittest.main()
