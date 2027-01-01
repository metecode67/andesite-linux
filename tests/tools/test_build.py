"""Overlay checks plus a native integration test when the seed is available."""
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


class Overlay(unittest.TestCase):
    def test_writable_layer_can_be_separate(self):
        opts = a.overlay_options(["aaa", "bbb", "/other drive/seed"], Path("/ram disk/pkg"))
        self.assertEqual(opts, "lowerdir=aaa:bbb:/other drive/seed,upperdir=/ram disk/pkg/upper,workdir=/ram disk/pkg/ovl")

    def test_reject_ambiguous_and_oversize_mount_options(self):
        for path in ("x,y", "x:y", "x\\y", "ü" * (os.sysconf("SC_PAGE_SIZE") // 2)):
            with self.subTest(path=path[:5]), self.assertRaises(a.Error):
                a.overlay_options([path], Path("/tmp"))

    def test_cleanup_after_failure_and_keep(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            overlay = base / "writable"
            overlay.mkdir()
            recipe = SimpleNamespace(name="demo", subpackages=[], fullversion="1-1", hash="a" * 64, is_meta=False)
            with mock.patch.multiple(a, **{k: base / k for k in ("SOURCES", "WORK", "REPO", "LOGS", "LAYERS", "LOCKS")}), \
                    mock.patch.dict(os.environ, ANDESITE_OVERLAY_WORK=str(overlay)), mock.patch.object(a, "say"):
                for keep in (False, True):
                    b = a.Builder(recipe, keep=keep)
                    with mock.patch.object(b, "prepare_sources", side_effect=a.Error("failed")):
                        with self.assertRaisesRegex(a.Error, "failed"):
                            b.build()
                    self.assertEqual(b.writable.parent, overlay)
                    self.assertEqual(b.writable.exists(), keep)
                    self.assertEqual(b.w.exists(), keep)


class BuildDeadline(unittest.TestCase):
    def test_zero_time_limit_never_launches_a_package(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        for cached, seeded, status in ((False, False, 3), (True, True, 3), (True, False, 0)):
            built = {"demo"} if cached else set()
            plan = {"demo": SimpleNamespace(hash="fixture")}, {}, {}, ["demo"], {"demo": set()}, built
            clock = SimpleNamespace(monotonic=lambda: 100)
            with self.subTest(cached=cached, seeded=seeded), \
                    mock.patch.dict(main.__globals__, time=clock, survey=lambda _, **kw: plan), \
                    mock.patch.object(sys, "argv", ["buildall", "--time-limit", "0", "--self-host"]), \
                    mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                    mock.patch.object(a, "seed_built", return_value=["demo"] if seeded else []), \
                    mock.patch("subprocess.Popen", side_effect=AssertionError("started beyond zero budget")) as start, \
                    mock.patch("subprocess.run", side_effect=AssertionError("rebuilt beyond zero budget")) as rebuild:
                self.assertEqual(main(), status)
                start.assert_not_called()
                rebuild.assert_not_called()

    def test_cache_survey_can_exhaust_either_build_phase(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        for cached, seeded, status in ((False, False, 3), (True, True, 3), (True, False, 0)):
            elapsed = 0

            def survey(_, **kw):
                nonlocal elapsed
                # The complete minute is spent planning, before a package starts.
                elapsed = 60
                built = {"demo"} if cached else set()
                return {"demo": SimpleNamespace(hash="fixture")}, {}, {}, ["demo"], {"demo": set()}, built

            clock = SimpleNamespace(monotonic=lambda: elapsed, time=lambda: 0)
            with self.subTest(cached=cached, seeded=seeded), mock.patch.dict(main.__globals__, time=clock, survey=survey), \
                    mock.patch.object(sys, "argv", ["buildall", "--time-limit", "1", "--self-host"]), \
                    mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                    mock.patch.object(a, "seed_built", return_value=["demo"] if seeded else []), \
                    mock.patch("subprocess.Popen", side_effect=AssertionError("started after deadline")):
                self.assertEqual(main(), status)

    def test_deadline_expires_while_preparing_next_launch(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        clock = SimpleNamespace(monotonic=lambda: 0)

        class SlowRecipe:
            @property
            def hash(self):
                clock.monotonic = lambda: 60
                return "fixture"

        plan = {"demo": SlowRecipe()}, {}, {}, ["demo"], {"demo": set()}, set()
        with mock.patch.dict(main.__globals__, time=clock, survey=lambda _, **kw: plan), \
                mock.patch.object(sys, "argv", ["buildall", "--time-limit", "1"]), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                mock.patch("subprocess.Popen", side_effect=AssertionError("started after deadline")):
            self.assertEqual(main(), 3)

    def test_progress_logging_does_not_start_a_late_worker(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        for seeded in (False, True):
            clock = SimpleNamespace(monotonic=lambda: 0)
            built = {"demo"} if seeded else set()
            plan = {"demo": SimpleNamespace(hash="fixture")}, {}, {}, ["demo"], {"demo": set()}, built

            def slow_log(message):
                if "building demo" in message:
                    clock.monotonic = lambda: 60

            with self.subTest(seeded=seeded), mock.patch.dict(main.__globals__, time=clock, survey=lambda _, **kw: plan), \
                    mock.patch.object(sys, "argv", ["buildall", "--time-limit", "1", "--self-host"]), \
                    mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say", side_effect=slow_log) as log, \
                    mock.patch.object(a, "seed_built", return_value=["demo"] if seeded else []), \
                    mock.patch("subprocess.Popen", side_effect=AssertionError("started after deadline")) as start, \
                    mock.patch("subprocess.run", side_effect=AssertionError("seed rebuild started after deadline")) as rebuild:
                self.assertEqual(main(), 3)
                start.assert_not_called()
                rebuild.assert_not_called()
                log.assert_any_call("not started demo: launch deadline reached")
                if not seeded:
                    self.assertTrue(any("not started 1" in call.args[0] for call in log.call_args_list))


class BuildDispatch(unittest.TestCase):
    def test_less_waits_for_ncurses_when_breaking_bootstrap_cycles(self):
        with mock.patch.object(a, "main"), mock.patch.object(a, "warn"):
            planner = runpy.run_path(str(TOP / "tools/buildall"))
            recipes, graph, errors, roots = planner["load_graph"](["less"])
            self.assertEqual(errors, {})
            order, edges = planner["order"](graph, roots)
        self.assertIn("ncurses", recipes["less"].depends)
        self.assertIn("ncurses", edges["less"])
        self.assertLess(order.index("ncurses"), order.index("less"))

    def test_fill_slots_and_wait_for_dependencies(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        edges = {"lib": set(), "app": {"lib"}, "other": set(), "extra": set()}
        recipes = {n: SimpleNamespace(hash=n) for n in edges}
        plan = recipes, {}, {}, list(edges), edges, set()
        running, waits = [], []

        def start(cmd):
            name = cmd[-1]
            running.append(name)
            return SimpleNamespace(poll=lambda: None if name in running else 0)

        def finish_one(*args):
            waits.append(tuple(running))
            running.pop()  # the second worker finishes before lib

        # After the first slot frees up, load briefly prevents starting extra.
        loads = iter([0, 2, 0])
        with mock.patch.dict(main.__globals__, survey=lambda _, **kw: plan), \
                mock.patch.object(sys, "argv", ["buildall", "-p", "2", "-l", "1"]), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                mock.patch("subprocess.Popen", start), mock.patch("os.getloadavg", lambda: (next(loads), 0, 0)), \
                mock.patch("os.waitid", finish_one), mock.patch("time.sleep", side_effect=[None]) as pause:
            self.assertEqual(main(), 0)
        pause.assert_called_once()
        self.assertEqual(waits, [("lib", "other"), ("lib", "extra"), ("lib",), ("app",)])

    def test_worker_failure_skips_dependent(self):
        # Use a real child. Waiting for an exit must not consume its status.
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        edges = {"lib": set(), "app": {"lib"}}
        recipes = {n: SimpleNamespace(hash=n) for n in edges}
        plan = recipes, {}, {}, list(edges), edges, set()
        started = []

        def start(cmd):
            started.append(cmd[-1])
            return subprocess.Popen(["false"])

        with mock.patch.dict(main.__globals__, survey=lambda _, **kw: plan, subprocess=SimpleNamespace(Popen=start)), \
                mock.patch.object(sys, "argv", ["buildall"]), mock.patch.object(a, "make_dirs"), \
                mock.patch.object(a, "say"), mock.patch("builtins.print") as output:
            self.assertEqual(main(), 1)
        self.assertEqual(started, ["lib"])
        output.assert_any_call("skipped app: needs lib")


class BuildCheck(unittest.TestCase):
    def test_check_rebuilds_up_to_date_packages(self):
        started = []

        class Proc:
            def __init__(self, cmd):
                started.append(cmd)

            def poll(self):
                return 0

        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]

        def survey(_, **kw):
            app = SimpleNamespace(hash="fixture", subpackages=[], fullversion="1-1")
            return {"app": app}, {}, {}, ["app"], {"app": set()}, {"app"}

        clock = SimpleNamespace(monotonic=lambda: 0, sleep=lambda _: None)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             subprocess=SimpleNamespace(Popen=Proc)), \
                mock.patch.object(sys, "argv", ["buildall", "--check"]), \
                mock.patch("os.waitid"), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"):
            self.assertEqual(main(), 0)
        self.assertEqual(started, [[sys.executable, str(TOP / "tools/mkpkg"),
                                    "--ignore-missing", "app", "--check"]])


    def test_check_retry_rebuilds_invalidated_completed_package(self):
        started = []
        elapsed = 0

        class Proc:
            def __init__(self, cmd):
                self.name = cmd[-2]
                started.append(self.name)

            def poll(self):
                return int(self.name == "app" and started.count("app") == 1)

        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]

        def survey(_, **kw):
            edited = "app" in started
            seq = ["kept", "lib", "app"]
            recipes = {n: SimpleNamespace(hash=f"{n}-{int(edited and n != 'kept')}",
                                          subpackages=[]) for n in seq}
            edges = {"kept": set(), "lib": set(), "app": {"kept", "lib"}}
            built = {"kept"} if edited else set(seq)
            return recipes, {}, {}, seq, edges, built

        def advance(*_):
            nonlocal elapsed
            elapsed += 6

        clock = SimpleNamespace(monotonic=lambda: elapsed, sleep=advance)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             changed=lambda n, _h: n == "app",
                             subprocess=SimpleNamespace(Popen=Proc)), \
                mock.patch.object(sys, "argv", ["buildall", "--check"]), \
                mock.patch("os.waitid", advance), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"):
            self.assertEqual(main(), 0)
        self.assertEqual(started, ["kept", "lib", "app", "lib", "app"])

    def test_self_host_rebuild_runs_check(self):
        started = []

        class Proc:
            def __init__(self, cmd):
                started.append(cmd)

            def poll(self):
                return 0

        def run(cmd):
            started.append(cmd)
            return SimpleNamespace(returncode=0)

        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]

        def survey(_, **kw):
            app = SimpleNamespace(hash="fixture", subpackages=[], fullversion="1-1")
            return {"app": app}, {}, {}, ["app"], {"app": set()}, {"app"}

        clock = SimpleNamespace(monotonic=lambda: 0, sleep=lambda _: None)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             subprocess=SimpleNamespace(Popen=Proc, run=run)), \
                mock.patch.object(sys, "argv", ["buildall", "--check", "--self-host"]), \
                mock.patch("os.waitid"), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                mock.patch.object(a, "seed_built", return_value=["app"]):
            self.assertEqual(main(), 0)
        self.assertEqual(started, [[sys.executable, str(TOP / "tools/mkpkg"),
                                    "--ignore-missing", "app", "--check"],
                                   [sys.executable, str(TOP / "tools/mkpkg"), "app", "--check"]])

class MkpkgEnvironment(unittest.TestCase):
    def run_mkpkg(self, *args, **environment):
        return subprocess.run([str(TOP / "tools/mkpkg"), *args],
                              env=dict(os.environ, **environment), text=True, capture_output=True, timeout=10)

    def test_bad_environment_is_a_usage_error_not_a_traceback(self):
        for variable, message in (("ANDESITE_JOBS", "ANDESITE_JOBS must be an integer"),
                                  ("ANDESITE_LOAD", "ANDESITE_LOAD must be a number")):
            with self.subTest(variable=variable):
                helped = self.run_mkpkg("--help", **{variable: "bad"})
                self.assertEqual(helped.returncode, 0, helped.stderr)
                self.assertIn("usage:", helped.stdout.lower())
                self.assertNotIn("Traceback", helped.stderr)

                rejected = self.run_mkpkg("somepackage", **{variable: "bad"})
                self.assertEqual(rejected.returncode, 2, rejected.stderr)
                self.assertIn(message, rejected.stderr)
                self.assertNotIn("Traceback", rejected.stderr)

    def test_invalid_budgets_stop_before_build_setup(self):
        cases = (
            ("ANDESITE_JOBS", "-j", ("0", "-2"), "must be at least 1"),
            ("ANDESITE_LOAD", "-l", ("nan", "+inf", "-inf", "1e309"), "must be a finite number"),
        )
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / "build"
            for var, flag, values, message in cases:
                for value in values:
                    for source in ("env", "argv"):
                        with self.subTest(var=var, value=value, source=source):
                            env = dict(ANDESITE_JOBS="2", ANDESITE_LOAD="1.25",
                                       ANDESITE_BUILD=str(build), ANDESITE_PACKAGES=tmp)
                            args = ["absent-fixture"]
                            if source == "env":
                                env[var] = value
                            else:
                                args.append(flag + value)
                            p = self.run_mkpkg(*args, **env)
                            self.assertEqual(p.returncode, 2, p.stderr)
                            self.assertIn(message, p.stderr)
                            self.assertNotIn("Traceback", p.stderr)
                            self.assertFalse(build.exists())

    def test_valid_cli_overrides_invalid_environment(self):
        with tempfile.TemporaryDirectory() as tmp:
            # The ordinary privilege/recipe check is reached, never a build.
            env = dict(ANDESITE_JOBS="0", ANDESITE_LOAD="nan", ANDESITE_PACKAGES=tmp,
                       ANDESITE_BUILD=str(Path(tmp) / "build"))
            for load in ("-1", "0", "1.25"):
                with self.subTest(load=load):
                    p = self.run_mkpkg("--jobs=3", "--load=" + load, "absent-fixture", **env)
                    self.assertEqual(p.returncode, 1, p.stderr)
                    self.assertRegex(p.stderr, "mkpkg must run as root|no recipe packages/absent-fixture")
                    self.assertNotIn("Traceback", p.stderr)


@unittest.skipUnless(os.geteuid() == 0 and (a.STAGE1 / "usr/bin/gcc").is_file(),
                     "native build test needs root and a stage1 seed")
class NativeBuild(unittest.TestCase):
    def test_separate_overlay_through_compilation_and_strip(self):
        with tempfile.TemporaryDirectory(dir=a.BUILD) as tmp:
            build = Path(tmp)
            (build / "stage1").symlink_to(a.STAGE1)
            recipe = build / "packages/hello"
            recipe.mkdir(parents=True)
            script = recipe / "recipe.sh"
            script.write_text('''name=hello
version=1
release=1
summary="Small build test"
license=MIT
url=https://example.org

build() {
    test -e /proc/1/stat && test -c /dev/null
    # GCC's install uses the shell's pwd inside a recursive make.
    mkdir obj
    printf 'all:\\n\\t@test "$$(pwd)" = "$(CURDIR)"\\n' >obj/Makefile
    make -C obj
    printf '#include <stdio.h>\\nint main(void) { puts("hello"); }\\n' | gcc -g -x c -o hello -
}
check() { test "$(./hello)" = hello; }
package() { install -Dm755 hello "$PKG/usr/bin/hello"; }
''')
            with tempfile.TemporaryDirectory(dir=os.getenv("ANDESITE_OVERLAY_WORK", tmp)) as overlay:
                env = dict(os.environ, ANDESITE_BUILD=tmp, ANDESITE_PACKAGES=str(recipe.parent),
                           ANDESITE_UNSIGNED="1", ANDESITE_OVERLAY_WORK=overlay)

                def run():
                    return subprocess.run([TOP / "tools/mkpkg", "--seed", "--check", "hello"], env=env,
                                          capture_output=True, text=True, timeout=90)
                result = run()
                self.assertEqual(result.returncode, 0, result.stderr)
                idx = a.Index(build / "repo" / a.DB)
                package = build / "repo" / idx.pkgs["hello"]["file"][0]
                self.assertIn("usr/bin/hello", a.read_meta(package, ".FILES"))
                self.assertIn("stripping 1 file", (build / "logs/hello.log").read_text())
                self.assertEqual(list(Path(overlay).iterdir()), [])

                # A failed check must clean up too and leave the last working package in place.
                digest = a.sha256_file(package)
                script.write_text(script.read_text().replace('test "$(./hello)" = hello', 'return 42'))
                result = run()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("check failed with status 42", result.stderr)
                self.assertEqual(a.sha256_file(package), digest)
                self.assertEqual(list(Path(overlay).iterdir()), [])


if __name__ == "__main__":
    unittest.main()
