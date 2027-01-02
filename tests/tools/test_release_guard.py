"""Check package releases against real committed PR previews and main pushes."""
import os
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
        for path in ("tools/check-releases", "tools/lib/andesite.py",
                     ".github/scripts/check-push-releases.sh"):
            dest = self.root / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(TOP / path, dest)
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

    def guard(self, base=True, status=0, env=None):
        args = [sys.executable, "-B", str(self.root / "tools/check-releases")]
        if base:
            args.append(self.base)
        result = subprocess.run(args, cwd=self.root, env=env, text=True, capture_output=True,
                                timeout=20)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def wrap_tool(self, name, script):
        bindir = self.root / "test-bin"
        bindir.mkdir(exist_ok=True)
        wrapper = bindir / name
        wrapper.write_text("#!/bin/sh\nset -eu\n" + script)
        wrapper.chmod(0o755)
        tmp = self.root / "scratch"
        tmp.mkdir(exist_ok=True)
        return dict(os.environ, PATH=str(bindir) + os.pathsep + os.environ["PATH"],
                    REAL_TOOL=shutil.which(name), TMPDIR=str(tmp))

    def test_duplicate_package_errors_are_preserved(self):
        self.recipe("app", source="src/app", extra="subpackages=(shared)")
        self.recipe("config", source="src/config", extra="subpackages=(shared)")
        self.commit()
        output = self.guard(status=1)
        self.assertIn("duplicate package shared in ", output)

    def test_recipe_errors_follow_sorted_name_order(self):
        self.write("packages/a-bad/recipe.sh", "name=a-bad\nversion=bad-version\nrelease=1\n")
        self.write("packages/z-bad/recipe.sh", "name=z-bad\nversion=bad-version\nrelease=1\n")
        self.commit()
        output = self.guard(status=1)
        self.assertIn("error: a-bad: bad version bad-version-1", output)
        self.assertNotIn("z-bad: bad version", output)

    def test_snapshot_reads_recipes_in_parallel(self):
        probe = self.root / "probe"
        lib = self.root / "tools/lib/andesite.py"
        lib.write_text(lib.read_text() + r'''

if os.environ.get("TEST_RECIPE_CONCURRENCY"):
    import threading, time
    _BaseRecipe = Recipe
    class Recipe(_BaseRecipe):
        _lock = threading.Lock()
        _active = 0
        _max = 0
        def __init__(self, name):
            with Recipe._lock:
                Recipe._active += 1
                Recipe._max = max(Recipe._max, Recipe._active)
            try:
                time.sleep(0.08)
                super().__init__(name)
            finally:
                with Recipe._lock:
                    Recipe._active -= 1
                    with open(os.environ["TEST_RECIPE_CONCURRENCY"], "w") as f:
                        f.write(str(Recipe._max))
''')
        env = dict(os.environ, TEST_RECIPE_CONCURRENCY=str(probe))
        self.guard(env=env)
        self.assertGreaterEqual(int(probe.read_text()), 2)

    def test_snapshots_use_one_tree_and_no_staged_archive(self):
        env = self.wrap_tool("tar", """
            test -z "$(find "$TMPDIR" -type f -print -quit)" || exit 22
            echo extract >> "$LOG"
            exec "$REAL_TOOL" "$@"
        """)
        log = self.root / "calls"
        env["LOG"] = str(log)
        self.guard(env=env)
        self.assertEqual(log.read_text().splitlines(), ["extract", "extract"])
        self.assertEqual(list(Path(env["TMPDIR"]).iterdir()), [])

    def test_successful_extractor_can_leave_tar_padding(self):
        # A tar reader can finish at the end marker, before the producer has
        # written every trailing zero block. Exceed the pipe's capacity.
        env = self.wrap_tool("git", """
            if [ "$3" != archive ]; then exec "$REAL_TOOL" "$@"; fi
            "$REAL_TOOL" "$@"
            if [ "$5" = -o ]; then exec >> "$6"; fi
            dd if=/dev/zero bs=65536 count=32 2>/dev/null
        """)
        self.guard(env=env)

    def test_archive_and_extractor_failures_are_not_swallowed(self):
        # A producer can send a complete valid tar, then exit unsuccessfully.
        env = self.wrap_tool("git", """
            if [ "$3" = archive ]; then "$REAL_TOOL" "$@"; exit 23; fi
            exec "$REAL_TOOL" "$@"
        """)
        self.assertIn("git archive failed (exit 23)", self.guard(status=1, env=env))
        self.assertEqual(list(Path(env["TMPDIR"]).iterdir()), [])
        # A failed producer's empty stream must not add misleading tar errors.
        env = self.wrap_tool("git", """
            if [ "$3" = archive ]; then echo "fixture git error" >&2; exit 23; fi
            exec "$REAL_TOOL" "$@"
        """)
        output = self.guard(status=1, env=env)
        self.assertIn("fixture git error", output)
        self.assertIn("git archive failed (exit 23)", output)
        self.assertNotIn("tar:", output)
        # Leave the real git unwrapped and reject the stream without reading it.
        (self.root / "test-bin/git").unlink()
        env = self.wrap_tool("tar", "echo 'fixture tar error' >&2; exit 24\n")
        output = self.guard(status=1, env=env)
        self.assertIn("fixture tar error", output)
        self.assertIn("cannot extract", output)
        self.assertEqual(list(Path(env["TMPDIR"]).iterdir()), [])

    def test_archive_attributes_are_applied_to_committed_sources(self):
        self.write(".gitattributes", "src/app/ignored export-ignore\nsrc/config export-subst\n")
        self.write("src/app/ignored", "old")
        self.write("src/config", "$Format:%H$\n")
        self.base = self.commit()
        self.write("src/app/ignored", "new")
        self.commit()
        # The ignored bytes do not change app, but the expanded commit ID changes config.
        output = self.guard(status=1)
        self.assertNotIn("app:", output)
        self.assertIn("config: 1.0-7 -> 1.0-7", output)

    def test_archive_preserves_link_targets_and_executable_bits(self):
        link = self.root / "src/app/link"
        link.symlink_to("data")
        self.base = self.commit()
        link.unlink()
        link.symlink_to("other")  # targets have identical bytes
        (self.root / "src/config").chmod(0o755)
        self.commit()
        output = self.guard(status=1)
        self.assertIn("app: 1.0-7 -> 1.0-7", output)
        self.assertIn("config: 1.0-7 -> 1.0-7", output)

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

    def push_guard(self, before, after, status=0):
        result = subprocess.run(
            ["bash", str(self.root / ".github/scripts/check-push-releases.sh"), before, after],
            cwd=self.root, text=True, capture_output=True, timeout=20,
        )
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def test_main_push_catches_shared_release_reuse(self):
        # Two shared-tree outputs were already bumped on main. A stale
        # preview comparing to their original release would still pass.
        self.recipe("second", source="src/app")
        original = self.commit()
        self.recipe("app", release=8, source="src/app")
        self.recipe("second", release=8, source="src/app")
        self.write("src/app/data", "first merged change")
        before = self.commit()
        self.write("src/app/other", "second merged change")
        after = self.commit()
        result = self.push_guard(before, after, status=1)
        self.assertIn("app: 1.0-8 -> 1.0-8", result)
        self.assertIn("second: 1.0-8 -> 1.0-8", result)
        self.push_guard(original, after)  # the wrong old base misses the bug
        self.recipe("app", release=9, source="src/app")
        self.recipe("second", release=9, source="src/app")
        self.push_guard(before, self.commit())

    def test_main_push_checks_whole_range_not_last_parent(self):
        self.write("src/app/data", "changed without bump")
        self.commit()
        self.write("docs/note.md", "unrelated follow-up")
        after = self.commit()
        result = self.push_guard(self.base, after, status=1)
        self.assertIn("app: 1.0-7 -> 1.0-7", result)

    def test_main_push_initial_or_missing_commits_and_wrong_checkout(self):
        zero = "0" * 40
        missing = "f" * 40
        self.assertIn("comparison not performed", self.push_guard(zero, self.base))
        self.assertIn("before commit " + missing + " is unavailable",
                      self.push_guard(missing, self.base, status=1))
        self.assertIn("no after commit", self.push_guard(self.base, zero, status=2))
        self.assertIn("BEFORE_SHA AFTER_SHA",
                      self.push_guard("HEAD", self.base, status=2))
        self.write("docs/note.md", "newer, different checkout")
        self.commit()
        self.assertIn("Expected pushed after commit",
                      self.push_guard(zero, self.base, status=1))

    def test_main_push_workflow_checks_every_exact_range(self):
        workflow = TOP / ".github/workflows/main-push-releases.yml"
        self.assertTrue(workflow.is_file())
        content = workflow.read_text()
        self.assertIn("push:\n    branches: [main]", content)
        self.assertNotRegex(content, r"(?m)^\s*concurrency:")
        self.assertNotRegex(content, r"(?m)^\s*paths(?:-ignore)?:")
        self.assertIn("ref: ${{ github.event.after }}", content)
        self.assertIn("fetch-depth: 0", content)
        self.assertIn("BEFORE: ${{ github.event.before }}", content)
        self.assertIn("AFTER: ${{ github.event.after }}", content)
        self.assertIn('bash .github/scripts/check-push-releases.sh "$BEFORE" "$AFTER"', content)

    def test_merge_preview_required_without_explicit_base(self):
        self.assertIn("expected a PR merge commit", self.guard(base=False, status=1))


if __name__ == "__main__":
    unittest.main()
