"""Only a verified, seed-free cache can skip a package slice or proceed to images."""
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PROBE = TOP / ".github/scripts/package-slice-ready.sh"
DEFAULT_RECIPE = ("name=base-devel\nversion=1\nrelease=1\nsummary=Example\n"
                  "url=https://example.invalid\nlicense=MIT\nsubpackages=(app-data)\n")


class PackageSlice(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Build the default package cache once and copy it into each test's
        # isolated tree. Custom recipes still use their own build.
        cls.template_tmp = tempfile.TemporaryDirectory(prefix="package-slice-template.")
        cls.addClassCleanup(cls.template_tmp.cleanup)
        root = Path(cls.template_tmp.name)
        build, packages = root / "build", root / "packages"
        recipe = packages / "base-devel/recipe.sh"
        recipe.parent.mkdir(parents=True)
        recipe.write_text(DEFAULT_RECIPE)
        env = dict(os.environ, ANDESITE_BUILD=str(build), ANDESITE_PACKAGES=str(packages),
                   ANDESITE_UNSIGNED="1")
        subprocess.run([sys.executable, "-B", "-c",
                        "from tools.lib import andesite as a; a.Builder(a.Recipe('base-devel')).build()"],
                       cwd=TOP, env=env, capture_output=True, check=True, timeout=15)
        cls.template_repo = build / "repo"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        self.packages = self.root / "packages"
        self.recipe = self.packages / "base-devel/recipe.sh"
        self.recipe.parent.mkdir(parents=True)
        self.recipe.write_text(DEFAULT_RECIPE)
        self.env = dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_PACKAGES=str(self.packages),
                        ANDESITE_UNSIGNED="1")

    def build_cache(self, name="base-devel"):
        # Real metapackage and subpackage plus the index and empty seed list.
        if name == "base-devel" and self.recipe.read_text() == DEFAULT_RECIPE:
            repo = self.build / "repo"
            repo.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(self.template_repo, repo)
            return
        subprocess.run([sys.executable, "-B", "-c",
                        f"from tools.lib import andesite as a; a.Builder(a.Recipe({name!r})).build()"],
                       cwd=TOP, env=self.env, capture_output=True, check=True, timeout=15)

    def ready(self, expected, cwd=TOP, env=None, diagnostic=None, cache=None,
              closed_stderr=False):
        """Check both probe modes, reusing cached results for unchanged snapshots."""
        output = "ready=" + ("true" if expected else "false") + "\n"
        runtime_env = self.env if env is None else env
        key = ((str(cwd), runtime_env.get("ANDESITE_BUILD"), closed_stderr)
               if cache is not None else None)
        results, pending = {}, []
        try:
            for required in (False, True):
                if cache is not None and (key, required) in cache:
                    results[required] = cache[key, required]
                    continue
                mode = ["--require-ready"] if required else []
                if closed_stderr:
                    args = ["bash", "-c", 'exec 2>&-; exec bash "$@"', "probe", str(PROBE), *mode]
                else:
                    args = ["bash", str(PROBE), *mode]
                pending.append((required, subprocess.Popen(
                    args, cwd=cwd, env=runtime_env, text=True,
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE)))
            for required, p in pending:
                stdout, stderr = p.communicate(timeout=15)
                results[required] = (p.returncode, stdout, stderr)
                if cache is not None:
                    cache[key, required] = results[required]
        finally:
            for _, p in pending:
                if p.poll() is None:
                    p.kill()
                p.wait()
        for required in (False, True):
            with self.subTest(required=required):
                returncode, stdout, stderr = results[required]
                self.assertEqual(returncode, int(required and not expected), stderr)
                if diagnostic is not None:
                    self.assertIn(diagnostic, stderr)
                if required:
                    # The final check also logs the plan when the index and marker are valid.
                    self.assertTrue(stdout.endswith(output), stdout)
                else:
                    self.assertEqual(stdout, output, stderr)

    def test_cold_then_complete_then_recipe_changed(self):
        self.ready(False, diagnostic="missing, empty or non-regular package index")
        self.build_cache()
        self.ready(True, diagnostic="verified seed-free plan")
        with self.recipe.open("a") as f:
            f.write("# changed input even with the same version\n")
        self.ready(False, diagnostic="dry-run plan incomplete or invalid")

    def test_all_other_packages_current_but_base_devel_missing(self):
        other = self.packages / "other"
        self.recipe.parent.rename(other)
        recipe = other / "recipe.sh"
        recipe.write_text(recipe.read_text().replace("name=base-devel", "name=other"))
        self.build_cache("other")
        self.ready(False, diagnostic="base-devel=missing, noncurrent or malformed rows=0")

    def test_equal_size_corrupt_or_missing_subpackage(self):
        self.build_cache()
        sub, = (self.build / "repo").glob("app-data-*.qpk")
        data = sub.read_bytes()
        sub.write_bytes(bytes([data[0] ^ 1]) + data[1:])
        self.ready(False)
        sub.unlink()
        self.ready(False)

    def test_seeded_or_missing_marker_never_skips(self):
        self.build_cache()
        marker = self.build / "repo/.seed-built"
        marker.write_text("base-devel\n")
        self.ready(False, diagnostic="seed-built marker is nonempty")
        marker.unlink()
        self.ready(False, diagnostic="missing or non-regular seed marker")
        target = self.root / "empty"
        target.touch()
        marker.symlink_to(target)
        self.ready(False, diagnostic="missing or non-regular seed marker")

    def test_index_must_be_a_regular_file_not_a_symlink(self):
        self.build_cache()
        db = self.build / "repo/andesite.db"
        moved = self.root / "old-index"
        db.rename(moved)
        db.symlink_to(moved)
        self.ready(False, diagnostic="missing, empty or non-regular package index")

    def test_probe_before_installing_host_tools(self):
        # Exercise the Bash recipe fallback as well as Python's archive digest
        # and recipe hash checks, without apt, make, zstd or a host quarry.
        with self.recipe.open("a") as f:
            f.write("if [[ $release == 1 ]]; then release=1; fi\n")
        self.build_cache()
        bin_dir = self.root / "bin"
        bin_dir.mkdir()
        for tool in ("bash", "awk"):
            (bin_dir / tool).symlink_to(shutil.which(tool))
        (bin_dir / "python3").symlink_to(sys.executable)
        env = dict(self.env, PATH=str(bin_dir))
        self.ready(True, env=env)
        sub, = (self.build / "repo").glob("app-data-*.qpk")
        sub.unlink()
        self.ready(False, env=env)

    def test_workflow_preserves_disk_preparation_but_defers_tools(self):
        workflow = (TOP / ".github/workflows/build.yml").read_text()
        packages = workflow.split("\n  packages:\n", 1)[1].split("\n  image:\n", 1)[0]
        self.assertIn("with: { mode: space }", packages)
        self.assertIn("with: { mode: tools }", packages)
        space = packages.index("with: { mode: space }")
        restore = packages.index("path: build/repo")
        probe = packages.index("run: bash .github/scripts/package-slice-ready.sh")
        tools = packages.index("with: { mode: tools }")
        seed = packages.index("path: stage1.tar.zst")
        self.assertLess(space, restore)
        self.assertLess(restore, probe)
        self.assertLess(probe, tools)
        self.assertLess(tools, seed)
        self.assertIn("if: steps.plan.outputs.ready != 'true'\n"
                      "        uses: ./.github/actions/prepare\n"
                      "        with: { mode: tools }", packages)
        self.assertEqual(packages.count("uses: ./.github/actions/prepare"), 2)
        action = (TOP / ".github/actions/prepare/action.yml").read_text()
        self.assertIn("default: all", action)
        self.assertIn("if: inputs.mode != 'tools'", action)
        self.assertIn("if: inputs.mode != 'space'", action)

    def cache_save_condition(self):
        workflow = (TOP / ".github/workflows/build.yml").read_text()
        packages, image = workflow.split("\n  packages:\n", 1)[1].split("\n  image:\n", 1)
        self.assertIn("KEY: repo-${{ github.run_id }}", workflow)
        self.assertEqual(packages.count("id: repo_cache"), 1)
        self.assertIn("uses: actions/cache/restore@v6\n"
                      "        id: repo_cache\n"
                      "        with:\n"
                      "          path: build/repo\n", packages)
        restore = packages.index("id: repo_cache")
        ready = packages.index("id: plan")
        save = packages.index("uses: actions/cache/save@v6")
        self.assertLess(restore, ready)
        self.assertLess(ready, save)
        self.assertNotIn("lookup-only:", packages)
        self.assertIn("restore-keys: |\n            ${{ env.KEY }}-\n            repo-", packages)
        self.assertIn("restore-keys: ${{ env.KEY }}-\n          fail-on-cache-miss: true", image)
        self.assertIn("bash .github/scripts/package-slice-ready.sh --require-ready", image)
        self.assertIn("key: ${{ env.KEY }}-${{ matrix.part }}-${{ github.run_attempt }}", packages)
        # Parse the actual folded 'if' scalar for the only save step. Fail
        # on any unsupported grouping/term rather than treating it as safe.
        before_save = packages[:save]
        marker = "      - if: >-\n"
        self.assertIn(marker, before_save)
        condition = " ".join(before_save.rsplit(marker, 1)[1].split())
        prefix, suffix = "${{ always() && (", ") }}"
        self.assertTrue(condition.startswith(prefix) and condition.endswith(suffix), condition)
        return condition[len(prefix):-len(suffix)].split(" || ")

    def save_needed(self, terms, *, ready="true", matched="repo-123-2-1",
                    outcome="success", failed=False, cancelled=False,
                    key="repo-123", attempt=1):
        # Model the documented Actions status/string predicates used by the
        # parsed expression. No action or repository cache is invoked.
        values = {
            "failure()": failed,
            "cancelled()": cancelled,
            "steps.repo_cache.outcome != 'success'": outcome.casefold() != "success",
            "steps.plan.outputs.ready != 'true'": ready.casefold() != "true",
            "!startsWith(steps.repo_cache.outputs.cache-matched-key, format('{0}-', env.KEY))":
                not matched.casefold().startswith((key + "-").casefold()),
            "!endsWith(steps.repo_cache.outputs.cache-matched-key, format('-{0}', github.run_attempt))":
                not matched.casefold().endswith(f"-{attempt}"),
        }
        self.assertTrue(set(terms) <= values.keys(), terms)
        return any(values[term] for term in terms)

    def test_save_only_when_needed_for_current_run_handoff(self):
        terms = self.cache_save_condition()

        def save(**kw):
            return self.save_needed(terms, **kw)

        cases = (
            ("ready-current", {}, False),
            ("ready-current-attempt-two", {"matched": "repo-123-2-2", "attempt": 2}, False),
            ("ready-earlier-attempt", {"matched": "repo-123-2-1", "attempt": 2}, True),
            ("similar-attempt-number", {"matched": "repo-123-2-12", "attempt": 2}, True),
            ("historic-fallback", {"matched": "repo-122-8-1"}, True),
            ("similar-run-id", {"matched": "repo-1234-8-1"}, True),
            ("no-separator", {"matched": "repo-123"}, True),
            ("cache-miss", {"matched": ""}, True),
            ("restore-failed", {"outcome": "failure"}, True),
            ("restore-skipped", {"outcome": "skipped"}, True),
            ("restore-unknown", {"outcome": ""}, True),
            ("needs-build", {"ready": "false"}, True),
            ("plan-missing", {"ready": ""}, True),
            ("prior-failure", {"failed": True}, True),
            ("cancelled", {"cancelled": True}, True),
        )
        for label, inputs, expected in cases:
            with self.subTest(label=label):
                self.assertEqual(save(**inputs), expected)

        # Model prefix restores choosing the most recent matching entry.
        # A historical complete cache must first be saved under this run's
        # key; after that the same complete cache serves remaining slices
        # and the image within this attempt.
        caches = ["repo-122-8-1"]
        saves = []
        for part in range(1, 9):
            matched = next((k for k in reversed(caches) if k.startswith("repo-123-")), caches[-1])
            if save(matched=matched):
                key = f"repo-123-{part}-1"
                caches.append(key)
                saves.append(key)
        self.assertEqual(saves, ["repo-123-1-1"])
        self.assertEqual(next(k for k in reversed(caches) if k.startswith("repo-123-")), saves[-1])

    def test_retry_promotes_older_complete_cache_over_newer_partial(self):
        terms = self.cache_save_condition()
        self.build_cache()
        complete = self.build
        partial = self.root / "partial"
        shutil.copytree(complete / "repo", partial / "repo")
        sub, = (partial / "repo").glob("app-data-*.qpk")
        sub.unlink()
        # The complete and partial snapshots do not change during the retry
        # model, so each probe mode really runs only once per snapshot.
        probes = {}
        self.ready(True, cache=probes)
        self.ready(False, env=dict(self.env, ANDESITE_BUILD=str(partial)), cache=probes)

        # Model actual cache matching: exact primary key, then primary
        # prefix, then the ordered restore-key prefixes (newest creation
        # first within a prefix). A rerun can restore an older complete
        # part-specific cache even after newer partial saves.
        caches = [(f"repo-123-{part}-1", partial if part < 8 else complete)
                  for part in range(1, 9)]

        def restore(primary, fallbacks):
            for prefix in [primary, *fallbacks]:
                exact = next((entry for entry in reversed(caches) if entry[0] == prefix), None)
                if exact is not None:
                    return exact
                match = next((entry for entry in reversed(caches) if entry[0].startswith(prefix)), None)
                if match is not None:
                    return match
            self.fail(f"no cache for {primary}")

        # Attempt two: parts 1–7 restore earlier partial part-specific
        # entries, do not finish within their build budget, and save newer
        # partial entries. Part 8 restores its older complete cache.
        for part in range(1, 9):
            matched, snapshot = restore(f"repo-123-{part}", ["repo-123-", "repo-"])
            self.assertEqual(matched, f"repo-123-{part}-1")
            ready = snapshot == complete
            self.ready(ready, env=dict(self.env, ANDESITE_BUILD=str(snapshot)), cache=probes)
            if self.save_needed(terms, ready="true" if ready else "false",
                                matched=matched, attempt=2):
                caches.append((f"repo-123-{part}-2", snapshot))

        # The image has no part-specific primary match. It must receive
        # the promoted complete cache, not the latest partial part 7.
        matched, snapshot = restore("repo-123-image", ["repo-123-"])
        self.ready(True, env=dict(self.env, ANDESITE_BUILD=str(snapshot)), cache=probes)
        self.assertEqual(matched, "repo-123-8-2")

    def test_unrecognised_mode_fails_closed(self):
        p = subprocess.run(["bash", str(PROBE), "--require"], cwd=TOP, env=self.env,
                           text=True, capture_output=True, timeout=15)
        self.assertNotEqual(p.returncode, 0, p.stderr)

    def test_empty_mixed_or_failed_plan_never_skips(self):
        self.build_cache()
        # Even a planner that prints plausible rows before it fails is not proof.
        planner = self.root / "tools/buildall"
        planner.parent.mkdir()
        for script, diagnostic in (
                (":", "base-devel=missing, noncurrent or malformed rows=0"),
                ("echo 'ok base-devel 1-1'; exit 7", "dry-run planner failed (exit 7)"),
                ("echo 'build app 1-1'; echo 'ok base-devel 1-1'",
                 "base-devel=present, noncurrent or malformed rows=1")):
            with self.subTest(script=script):
                planner.write_text("#!/bin/sh\n" + script + "\n")
                planner.chmod(0o755)
                self.ready(False, self.root, diagnostic=diagnostic)

    def test_default_diagnostics_are_bounded_and_do_not_log_plan_rows(self):
        self.build_cache()
        planner = self.root / "tools/buildall"
        planner.parent.mkdir()
        count = self.root / "calls"
        planner.write_text("#!/bin/sh\nprintf '%s\\n' call >> calls\n"
                           "echo 'ok base-devel 1-1'\n"
                           "echo 'fixture-row-not-for-log'\n")
        planner.chmod(0o755)
        p = subprocess.run(["bash", str(PROBE)], cwd=self.root, env=self.env,
                           text=True, capture_output=True, timeout=15)
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout, "ready=false\n")
        self.assertEqual(count.read_text(), "call\n")  # no second planner pass
        self.assertIn("base-devel=present, noncurrent or malformed rows=1", p.stderr)
        self.assertIn("dry-run plan incomplete or invalid", p.stderr)
        self.assertNotIn("fixture-row-not-for-log", p.stderr)
        self.assertLess(len(p.stderr), 300)

    def test_closed_stderr_keeps_ready_protocol(self):
        def closed(expected):
            self.ready(expected, closed_stderr=True)
        closed(False)  # missing index
        self.build_cache()
        closed(True)
        with self.recipe.open("a") as f:
            f.write("# stale cache\n")
        closed(False)  # invalid plan also emits an AWK diagnostic


if __name__ == "__main__":
    unittest.main()
