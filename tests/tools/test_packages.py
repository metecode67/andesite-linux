"""Exercise the build tools on small local recipes, without a seed or root."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


class Recipes(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.packages = Path(tmp.name) / "packages"
        self.build = Path(tmp.name) / "build"

    def recipe(self, name, body="", version="1", license="MIT"):
        directory = self.packages / name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "recipe.sh").write_text(
            f"name={name}\nversion={version}\nrelease=1\nsummary=Example\n"
            f"url=https://example.org/\nlicense={license}\n{body}\n")

    def tool(self, command, *args, status=0):
        return self.run_command(TOP / "tools" / command, *args, status=status)

    def run_command(self, *args, status=0):
        env = dict(os.environ, ANDESITE_PACKAGES=str(self.packages), ANDESITE_BUILD=str(self.build))
        result = subprocess.run(args, text=True, capture_output=True, env=env,
                                cwd=TOP, timeout=10)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, status, output)
        self.assertNotIn("Traceback", output)
        return output

    def test_continued_dependency_array_has_no_phantom_entries(self):
        self.recipe("core")
        self.recipe("helper")
        self.recipe("app", "depends=(\\\n"
                           "  co\\\nre \\\n"
                           "  # selected helpers\n"
                           "  helper \\\n"
                           ")")
        self.assertEqual(self.tool("buildall", "--dry-run", "app"),
                         "build core 1-1\nbuild helper 1-1\nbuild app 1-1\n")
        self.tool("lint")
        # An explicitly quoted empty element is a real (invalid) dependency.
        self.recipe("app", "depends=(core '' helper)")
        self.assertIn("bad dependency ''", self.tool("buildall", "--dry-run", "app", status=1))

    def test_versioned_subpackage_provider(self):
        self.recipe("old", "provides=(backend)", version="9")
        self.recipe("suite", "subpackages=(driver-lib)\nprovides_driver_lib=(backend=2)\npackage_driver_lib() { :; }")
        self.recipe("frontend", "makedepends=('backend>=2')")
        self.tool("lint")
        plan = self.tool("buildall", "-n", "frontend")
        self.assertEqual(plan.splitlines(), ["build suite 1-1", "build frontend 1-1"])
        self.assertEqual(self.tool("buildall", "-n", "driver-lib"), "build suite 1-1\n")

    def test_build_plan_prioritizes_resolved_targets_and_their_dependencies(self):
        self.recipe("alpha")
        self.recipe("prep")
        self.recipe("api", version="1")
        self.recipe("suite", "makedepends=(prep)\nsubpackages=(driver)\n"
                    "provides_driver=(api=2)\npackage_driver() { :; }")
        for target in ("suite", "suite>=1", "driver", "driver>=1", "api>=2"):
            with self.subTest(target=target):
                # api>=2 must select driver's owning recipe, not the older
                # real api package. prep must precede suite in every spelling.
                plan = self.tool("buildall", "-n", target, "alpha")
                self.assertEqual(plan.splitlines(), ["build prep 1-1", "build suite 1-1", "build alpha 1-1"])
        self.assertEqual(self.tool("buildall", "-n", "alpha", "api>=2").splitlines(),
                         ["build alpha 1-1", "build prep 1-1", "build suite 1-1"])

    def test_targeted_build_ignores_unrelated_unreadable_recipe(self):
        self.recipe("app", "depends=(runtime)")
        self.recipe("runtime")
        self.recipe("unfinished", "name=wrong")
        self.assertEqual(self.tool("buildall", "-n", "app"),
                         "build runtime 1-1\nbuild app 1-1\n")
        for name in ("runtime", "app"):
            self.run_command(sys.executable, "-B", "-c",
                             f"from tools.lib import andesite as a; a.Builder(a.Recipe({name!r})).build()")
        self.assertIn("built 0, failed 0, skipped 0", self.tool("buildall", "app"))
        for args in ((), ("--self-host", "app")):
            self.assertIn("unfinished: recipe says name=wrong",
                          self.tool("buildall", "-n", *args, status=1))

    def test_targeted_build_rejects_unreadable_dependencies(self):
        self.recipe("broken", "name=wrong")
        self.recipe("app", "depends=(library)")
        for body in ("depends=('broken>=1')", "makedepends=(broken)",
                     "subpackages=(library-extra)\ndepends_library_extra=(broken)\n"
                     "package_library_extra() { :; }"):
            with self.subTest(body=body):
                self.recipe("library", body)
                plan = self.tool("buildall", "-n", "app", status=1)
                self.assertIn("broken: recipe says name=wrong", plan)
                self.assertIn("library: no recipe satisfies dependency broken", plan)
                self.assertIn("skipped app: needs library",
                              self.tool("buildall", "app", status=1))
        # A virtual provider cannot conceal a broken recipe bearing the
        # requested name, even for a versioned request.
        self.recipe("alternative", "provides=(broken=2)", version="2")
        for target in ("broken", "broken>=1", "app"):
            plan = self.tool("buildall", "-n", target, status=1)
            self.assertIn("broken: recipe says name=wrong", plan)
            self.assertNotIn("build alternative", plan)
        self.assertIn("no recipe for: absent", self.tool("buildall", "-n", "absent", status=1))

    def test_unreadable_recipe_name_cannot_overlap_split_package(self):
        self.recipe("broken", "name=wrong")
        self.recipe("suite", "subpackages=(broken)\npackage_broken() { :; }")
        self.recipe("app")
        # The recipe directory is itself a claimed output name, even when
        # its metadata cannot be read. Do not allow ambiguous global names.
        for targets in ((), ("suite",), ("broken",), ("broken>=1",), ("app",)):
            with self.subTest(targets=targets):
                plan = self.tool("buildall", "-n", *targets, status=1)
                self.assertIn("broken: recipe says name=wrong", plan)
                self.assertIn("suite: package output broken conflicts with unreadable recipe", plan)

    def test_unavailable_version(self):
        self.recipe("runtime", "provides=(api=1)")
        for dep in ("runtime>=2", "api>=2"):
            with self.subTest(dep=dep):
                self.recipe("app", f"depends=('{dep}')")
                self.assertIn(dep, self.tool("lint", "app", status=1))
                self.assertIn(dep, self.tool("buildall", "-n", "app", status=1))

    def test_bad_provide_is_a_recipe_error(self):
        self.recipe("suite", "subpackages=(driver)\nprovides_driver=('bad==2')\npackage_driver() { :; }")
        self.assertIn("bad==2", self.tool("lint", status=1))
        self.assertIn("bad==2", self.tool("buildall", "-n", status=1))
        self.recipe("app")
        self.assertIn("bad==2", self.tool("buildall", "-n", "app", status=1))

    def test_duplicate_output(self):
        self.recipe("suite", "subpackages=(driver)\npackage_driver() { :; }")
        self.recipe("driver")
        self.assertIn("duplicate package driver", self.tool("lint", status=1))
        self.assertIn("duplicate package driver", self.tool("buildall", "-n", status=1))
        self.recipe("app")
        self.assertIn("duplicate package driver", self.tool("buildall", "-n", "app", status=1))

    def test_invalid_parallelism(self):
        self.recipe("app")
        for n in ("0", "-1"):
            self.assertIn("--parallel", self.tool("buildall", "-p", n, "-n", status=2))

    def test_invalid_build_deadlines(self):
        self.recipe("app")
        for minutes in ("-1", "nan", "inf", "-inf", "1e308"):
            with self.subTest(minutes=minutes):
                self.assertIn("--time-limit", self.tool("buildall", f"--time-limit={minutes}", "-n", status=2))

    def test_license_expressions(self):
        good = ('"MIT"', '"GPL-2.0-or-later AND LGPL-2.1-or-later"', '"Apache-2.0 OR MIT"',
                '"GPL-3.0-only WITH GCC-exception-3.1"', '"(MIT OR Apache-2.0) AND BSD-3-Clause"',
                '"custom: Intel Microcode License"', '"LicenseRef-Proprietary"',
                '"GPL-2.0+"', '"GPL-2.0-or-later+"')
        bad = ('"GPL-2.0-only LGPL-2.1-only"', '"MIT AND"', '"MIT and Apache-2.0"', '"MIT, Apache-2.0"',
               '"(MIT OR Apache-2.0"', '"MIT WITH"', '"GPL-2.0++"', '"MIT++"', '"++/MIT"',
               '"LicenseRef-Proprietary+"', '"GPL-2.0+foo"')
        # These metadata-only recipes share no dependencies or sources. Check
        # all valid cases in one real lint invocation, then each invalid case
        # by its own recipe name in a second invocation.
        for i, license in enumerate(good):
            self.recipe(f"good-{i}", license=license)
        self.assertEqual(self.tool("lint"), f"{len(good)} recipes checked, 0 errors\n")
        for i, license in enumerate(bad):
            self.recipe(f"bad-{i}", license=license)
        lines = self.tool("lint", status=1).splitlines()
        self.assertEqual(lines[-1], f"{len(good) + len(bad)} recipes checked, {len(bad)} errors")
        self.assertEqual(len(lines) - 1, len(bad))
        for i, license in enumerate(bad):
            with self.subTest(license=license):
                value = license[1:-1]  # the recipe supplies a quoted expression
                prefix = f"bad-{i}: error: bad license expression {value!r}"
                self.assertEqual(sum(line.startswith(prefix) for line in lines[:-1]), 1, lines)

    def test_metapackage_shell_does_not_build_or_modify_repository(self):
        self.recipe("base")
        # Run the actual CLI. Only the root check is mocked: a metapackage
        # has no mount or seed and its normal build is already rootless.
        script = """
import os, runpy, sys
from unittest.mock import patch
sys.argv = ["tools/mkpkg", *sys.argv[1:]]
with patch.object(os, "geteuid", return_value=0):
    runpy.run_path(sys.argv[0], run_name="__main__")
"""
        repo = self.build / "repo"
        for args in ((), ("--if-needed",)):
            with self.subTest(cached=False, args=args):
                output = self.run_command(sys.executable, "-B", "-c", script,
                                          "--shell", *args, "base", status=1)
                self.assertIn("base: metapackage has no build root", output)
                self.assertFalse(list(repo.iterdir()))
        self.run_command(sys.executable, "-B", "-c", script, "base")
        before = {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in repo.iterdir()}
        for args in ((), ("--if-needed",)):
            with self.subTest(cached=True, args=args):
                output = self.run_command(sys.executable, "-B", "-c", script,
                                          "--shell", *args, "base", status=1)
                self.assertIn("base: metapackage has no build root", output)
                after = {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in repo.iterdir()}
                self.assertEqual(before, after)

    def test_metapackage_needs_no_seed_rebuild(self):
        self.recipe("base", "depends=(runtime)")
        self.recipe("runtime")
        # A former compiled package can become a metapackage. Keep other
        # entries in the order needed for the self-hosted rebuild.
        seeded = self.build / "repo/.seed-built"
        seeded.parent.mkdir(parents=True)
        seeded.write_text("runtime\nbase\ntoolchain\n")
        self.run_command(sys.executable, "-B", "-c",
                         "from tools.lib import andesite as a; a.Builder(a.Recipe('base')).build()")
        self.assertEqual(seeded.read_text(), "runtime\ntoolchain\n")
        self.assertIn("ok    base 1-1", self.tool("buildall", "--self-host", "-n", "base"))

    def test_incomplete_cache(self):
        # Build a real metapackage. No chroot or upstream sources are needed.
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        self.assertEqual(self.tool("buildall", "-n"), "ok    app 1-1\n")
        archive, = (self.build / "repo").glob("*.qpk")
        archive.write_bytes(b"short")
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")
        archive.unlink()
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")

        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        original = archive.read_bytes()
        archive.write_bytes(bytes([original[0] ^ 1]) + original[1:])
        self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")

    def test_cache_disappears_during_digest(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        self.assertEqual(self.tool("buildall", "-n"), "ok    app 1-1\n")
        archive, = (self.build / "repo").glob("*.qpk")
        # Remove the real package just after is_built() has checked its stat.
        # Run the usual buildall entry point with the digest call intercepted
        # to make the race deterministic, without sleeps or parallel timing.
        script = """
import runpy
import sys
from pathlib import Path
sys.path.insert(0, "tools/lib")
import andesite as a
archive = Path(sys.argv[1])
original = a.sha256_file
def disappear(path):
    if path == archive:
        path.unlink()
    return original(path)
a.sha256_file = disappear
sys.argv = ["tools/buildall", "-n", "app"]
runpy.run_path("tools/buildall", run_name="__main__")
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script, str(archive)),
                         "build app 1-1\n")
        self.assertFalse(archive.exists())

    def test_index_cache_detects_atomic_replacement(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        archive, = (self.build / "repo").glob("*.qpk")
        cache = self.build / "repo/.cache.json"
        before = cache.read_text()
        stat = archive.stat()
        replacement = archive.with_name(".replacement.qpk")
        replacement.write_bytes(archive.read_bytes())
        os.utime(replacement, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        os.replace(replacement, archive)
        os.utime(archive, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.update_index()")
        self.assertNotEqual(cache.read_text(), before)

    def test_damaged_package_keeps_its_checksum(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        archive, = (self.build / "repo").glob("*.qpk")
        was, data = archive.stat(), bytearray(archive.read_bytes())
        data[-1] ^= 1
        archive.unlink()  # as when a cache is unpacked: a new file with the old time
        archive.write_bytes(data)
        os.utime(archive, ns=(was.st_atime_ns, was.st_mtime_ns))
        for _ in range(2):  # it is not forgotten either
            self.assertIn("is damaged", self.run_command(
                sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.update_index()"))
            self.assertEqual(self.tool("buildall", "-n"), "build app 1-1\n")

    def test_truncated_cached_package_does_not_block_unrelated_builds(self):
        def build(name):
            return self.run_command(sys.executable, "-B", "-c",
                                    f"from tools.lib import andesite as a; a.Builder(a.Recipe({name!r})).build()")

        self.recipe("cached")
        build("cached")
        archive, = (self.build / "repo").glob("*.qpk")
        archive.write_bytes(b"short")
        for name in ("another", "unrelated"):
            self.recipe(name)
            self.assertIn("is damaged", build(name))
            self.assertCountEqual(self.tool("buildall", "-n", name, "cached").splitlines(),
                                  [f"ok    {name} 1-1", "build cached 1-1"])
            # The original checksum is needed even if cache metadata is missing.
            (self.build / "repo/.cache.json").unlink()
        self.recipe("cached", "summary=Updated")
        build("cached")
        self.assertEqual(self.tool("buildall", "-n"),
                         "ok    another 1-1\nok    cached 1-1\nok    unrelated 1-1\n")

    def test_warm_layer_reuse_does_not_touch_cached_directory(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c",
                         "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        script = """
import os
import sys
from unittest.mock import patch
sys.path.insert(0, "tools/lib")
import andesite as a
info = a.Index().pkgs["app"]
with a.lock("repo", shared=True):
    lid = a.layer_for(info)  # cold: real archive validation and unpack
    layer = a.LAYERS / lid
    os.utime(layer, ns=(1_000_000_000, 1_000_000_000))
    before = layer.stat()
    with (patch.object(a, "sha256_file", side_effect=AssertionError("hashed warm layer")),
          patch.object(a.subprocess, "run", side_effect=AssertionError("unpacked warm layer"))):
        for _ in range(3):
            assert a.layer_for(info) == lid
    after = layer.stat()
    assert (after.st_atime_ns, after.st_mtime_ns, after.st_ctime_ns) == (
        before.st_atime_ns, before.st_mtime_ns, before.st_ctime_ns), "warm layer timestamps changed"
# Recency is not a collection policy: this old, still-indexed layer stays.
with a.lock("repo"):
    a.collect_layers()
assert layer.is_dir()
print("reused without a timestamp write")
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script),
                         "reused without a timestamp write\n")

    def test_layer_cache_verifies_archive(self):
        for name in ("alpha", "beta"):
            self.recipe(name)
            self.run_command(sys.executable, "-B", "-c",
                             f"from tools.lib import andesite as a; a.Builder(a.Recipe({name!r})).build()")
        script = """
import sys
sys.path.insert(0, "tools/lib")
import andesite as a
idx = a.Index()
info, other = idx.pkgs["alpha"], idx.pkgs["beta"]
archive = a.REPO / info["file"][0]
archive.write_bytes((a.REPO / other["file"][0]).read_bytes())
try:
    a.layer_for(info)
except a.Error as e:
    print("refused:", e)
else:
    raise SystemExit("layer_for accepted a replaced archive")
assert not (a.LAYERS / info["sha256"][0][:10]).exists(), "damaged archive was cached"
print("uncached")
"""
        output = self.run_command(sys.executable, "-B", "-c", script)
        self.assertIn("refused:", output)
        self.assertIn("damaged", output)
        self.assertIn("uncached", output)

    def test_layer_cache_rejects_bad_type_or_size_before_hashing(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c",
                         "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        script = """
import os
import sys
from unittest.mock import patch
sys.path.insert(0, "tools/lib")
import andesite as a
info = a.Index().pkgs["app"]
archive = a.REPO / info["file"][0]
layer = a.LAYERS / info["sha256"][0][:10]
for kind in ("fifo", "wrong-size"):
    archive.unlink()
    if kind == "fifo":
        os.mkfifo(archive)
    else:
        archive.write_bytes(b"")
    # A FIFO has no writer. Fail deterministically if hashing is attempted,
    # rather than waiting on an open() that blocks in the broken code.
    with patch.object(a, "sha256_file", side_effect=AssertionError("hashed " + kind)):
        try:
            a.layer_for(info)
        except a.Error as e:
            assert "damaged" in str(e), e
        else:
            raise AssertionError("accepted " + kind)
    assert not layer.exists()
    print("refused", kind)
"""
        output = self.run_command(sys.executable, "-B", "-c", script)
        self.assertEqual(output, "refused fifo\nrefused wrong-size\n")

    def test_layer_cache_verifies_equal_size_archive(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c",
                         "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        script = """
import sys
sys.path.insert(0, "tools/lib")
import andesite as a
info = a.Index().pkgs["app"]
archive = a.REPO / info["file"][0]
original = archive.read_bytes()
archive.write_bytes(bytes([original[0] ^ 1]) + original[1:])
assert archive.stat().st_size == int(info["csize"][0])
try:
    a.layer_for(info)
except a.Error as e:
    assert "damaged" in str(e), e
else:
    raise AssertionError("accepted equal-size corruption")
assert not (a.LAYERS / info["sha256"][0][:10]).exists()
archive.write_bytes(original)
assert (a.LAYERS / a.layer_for(info)).is_dir()
print("verified")
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script), "verified\n")

    def test_check_plans_to_rebuild_built_package(self):
        self.recipe("app")
        self.run_command(sys.executable, "-B", "-c", "from tools.lib import andesite as a; a.Builder(a.Recipe('app')).build()")
        self.assertEqual(self.tool("buildall", "-n"), "ok    app 1-1\n")
        self.assertEqual(self.tool("buildall", "-n", "--check"), "build app 1-1\n")

    def test_ties_use_output_name_and_real_packages_win(self):
        self.recipe("bundle", "subpackages=(zzz)\nprovides_zzz=(api)\npackage_zzz() { :; }")
        self.recipe("lib", "provides=(api)")
        self.assertEqual(self.tool("buildall", "-n", "api"), "build lib 1-1\n")
        self.recipe("api")
        self.assertEqual(self.tool("buildall", "-n", "api"), "build api 1-1\n")

    def test_plain_recipes_do_not_run_bash_per_recipe(self):
        self.recipe("plain", "_extra=7 _other=8\nsubpackages=(plain-extra)\n"
                             "summary_plain_extra=Extra\npackage() { :; }\n"
                             "package_plain_extra() { :; }\ndepends_plain_extra=(plain)\n",
                    version="2.1")
        self.recipe("expanded", "version=2.3.4\n"
                                "sources=(\"https://example.org/${version%.*}/x-$version.tar.gz\")\n"
                                "sha256=(\"" + "0" * 64 + "\")\npackage() { :; }\n")
        script = """
import subprocess, sys
sys.path.insert(0, "tools/lib")
import andesite as a
calls = []
real = subprocess.Popen
def counting(*args, **kwargs):
    calls.append(args[0])
    return real(*args, **kwargs)
subprocess.Popen = counting
plain, expanded = a.Recipe("plain"), a.Recipe("expanded")
print(plain.fullversion, plain.has("package"), plain.has("package_plain_extra"),
      plain.sub("depends", "plain-extra"), plain.vars["subpackages"])
print(expanded.vars["sources"][0])
print("bash", len(calls))
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script),
                         "2.1-1 True True ['plain'] ['plain-extra']\n"
                         "https://example.org/2.3/x-2.3.4.tar.gz\n"
                         "bash 0\n")

    def test_recipe_shell_operators_and_complex_functions_use_bash(self):
        self.recipe("semicolon", "version=2; summary=correct\n")
        self.recipe("and", "version=3&&summary=correct\n")
        self.recipe("or", "version=4||version=5\n")
        self.recipe("pipe", "summary=ignored|:\n")
        self.recipe("redirect", "summary=redirected>/dev/null\n")
        self.recipe("quoted", 'summary=";|&<>"\n')
        self.recipe("escaped", r"summary=\;\|\&\<\>" + "\n")
        self.recipe("function", 'package() { if :; then :; fi; }\n')
        self.recipe("bad-function", "package() { if :; then :; }\n")
        self.recipe("joined-comment", "package() { :; }#not-a-comment\n")
        self.recipe("reserved-function", "if() { :; }\n")
        # Tilde expansion after a colon in an assignment belongs to Bash.
        # Don't rely on the test runner's actual home directory.
        self.recipe("tilde", "HOME=/example-home\nsummary=prefix:~\n")
        self.recipe("crlf")
        crlf = self.packages / "crlf/recipe.sh"
        crlf.write_bytes(crlf.read_bytes().replace(b"\n", b"\r\n"))
        script = """
import subprocess, sys
sys.path.insert(0, "tools/lib")
import andesite as a
calls = []
real = subprocess.Popen
def counting(*args, **kwargs):
    calls.append(args[0])
    return real(*args, **kwargs)
subprocess.Popen = counting
for name, version, summary, package, fallback in (
    ("semicolon", "2", "correct", False, True),
    ("and", "3", "correct", False, True),
    ("or", "4", "Example", False, True),
    ("pipe", "1", "Example", False, True),
    ("redirect", "1", "redirected", False, True),
    ("quoted", "1", ";|&<>", False, False),
    ("escaped", "1", ";|&<>", False, False),
    ("function", "1", "Example", True, True),
    ("tilde", "1", "prefix:/example-home", False, True),
):
    before = len(calls)
    r = a.Recipe(name)
    assert (r.version, r.summary, r.has("package")) == (version, summary, package), name
    assert len(calls) - before == int(fallback), name
for name in ("bad-function", "joined-comment", "reserved-function", "crlf"):
    before = len(calls)
    try:
        a.Recipe(name)
    except a.Error:
        assert len(calls) - before == 1, name
    else:
        raise AssertionError("accepted malformed recipe: " + name)
print("Bash semantics preserved")
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script),
                         "Bash semantics preserved\n")

    def test_recipe_fallback_and_errors_stay_with_bash(self):
        self.recipe("complex", "sources=(\"c-$version.tar.gz::https://example.org/$(printf c)/$version.tar.gz\")\n"
                               "sha256=(\"" + "0" * 64 + "\")\n"
                               "package() {\n\tcat <<EOF\npackage() { :; }\nEOF\n}\n")
        self.recipe("printy", "echo should not be printed\n")
        self.recipe("broken", "package( { :; }\n")
        alt = self.build / "alt"
        (alt / "packages/versioned").mkdir(parents=True)
        (alt / "distro.conf").write_text(
            'DISTRO_NAME="Alt"\nDISTRO_VERSION=9.9\nDISTRO_TARGET=x86_64-alt-linux-musl\n')
        (alt / "packages/versioned/recipe.sh").write_text(
            "name=versioned\nversion=$DISTRO_VERSION\nrelease=1\nsummary=x\n"
            "url=https://example.org/\nlicense=MIT\npackage() { :; }\n")
        script = """
from pathlib import Path
import subprocess, sys
sys.path.insert(0, "tools/lib")
import andesite as a
calls = []
real = subprocess.Popen
def counting(*args, **kwargs):
    calls.append(args[0])
    return real(*args, **kwargs)
subprocess.Popen = counting
r = a.Recipe("complex")
print(r.vars["sources"][0], r.has("package"), len(calls))
for name in ("printy", "broken"):
    try:
        a.Recipe(name)
    except a.Error as e:
        print(str(e).splitlines()[0])
old_top, old_packages = a.TOP, a.PACKAGES
a.TOP, a.PACKAGES = Path(sys.argv[1]), Path(sys.argv[1]) / "packages"
print(a.Recipe("versioned").version)
a.TOP, a.PACKAGES = old_top, old_packages
print(len(calls))
"""
        self.assertEqual(self.run_command(sys.executable, "-B", "-c", script, str(alt)),
                         "c-1.tar.gz::https://example.org/c/1.tar.gz True 1\n"
                         "printy: recipe.sh must not print anything\n"
                         "broken: cannot read recipe.sh:\n"
                         "9.9\n3\n")


if __name__ == "__main__":
    unittest.main()
