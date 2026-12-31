"""Overlay checks plus a native integration test when the seed is available."""
import os
from pathlib import Path
import runpy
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
    def test_cache_survey_can_exhaust_either_build_phase(self):
        with mock.patch.object(a, "main"):
            main = runpy.run_path(str(TOP / "tools/buildall"))["main"]
        for cached, seeded, status in ((False, False, 3), (True, True, 3), (True, False, 0)):
            elapsed = 0

            def survey(_):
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

        def survey(_):
            app = SimpleNamespace(hash="fixture", subpackages=[], fullversion="1-1")
            return {"app": app}, {}, {}, ["app"], {"app": set()}, {"app"}

        clock = SimpleNamespace(monotonic=lambda: 0, sleep=lambda _: None)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             subprocess=SimpleNamespace(Popen=Proc)), \
                mock.patch.object(sys, "argv", ["buildall", "--check"]), \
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

        def survey(_):
            edited = "app" in started
            seq = ["kept", "lib", "app"]
            recipes = {n: SimpleNamespace(hash=f"{n}-{int(edited and n != 'kept')}",
                                          subpackages=[]) for n in seq}
            edges = {"kept": set(), "lib": set(), "app": {"kept", "lib"}}
            built = {"kept"} if edited else set(seq)
            return recipes, {}, {}, seq, edges, built

        def sleep(_):
            nonlocal elapsed
            elapsed += 6

        clock = SimpleNamespace(monotonic=lambda: elapsed, sleep=sleep)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             changed=lambda n, _h: n == "app",
                             subprocess=SimpleNamespace(Popen=Proc)), \
                mock.patch.object(sys, "argv", ["buildall", "--check"]), \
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

        def survey(_):
            app = SimpleNamespace(hash="fixture", subpackages=[], fullversion="1-1")
            return {"app": app}, {}, {}, ["app"], {"app": set()}, {"app"}

        clock = SimpleNamespace(monotonic=lambda: 0, sleep=lambda _: None)
        with mock.patch.dict(main.__globals__, time=clock, survey=survey,
                             subprocess=SimpleNamespace(Popen=Proc, run=run)), \
                mock.patch.object(sys, "argv", ["buildall", "--check", "--self-host"]), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say"), \
                mock.patch.object(a, "seed_built", return_value=["app"]):
            self.assertEqual(main(), 0)
        self.assertEqual(started, [[sys.executable, str(TOP / "tools/mkpkg"),
                                    "--ignore-missing", "app", "--check"],
                                   [sys.executable, str(TOP / "tools/mkpkg"), "app", "--check"]])

@unittest.skipUnless(os.geteuid() == 0 and (a.STAGE1 / "usr/bin/gcc").is_file(),
                     "native build test needs root and a stage1 seed")
class NativeBuild(unittest.TestCase):
    def test_separate_overlay_through_compilation_and_strip(self):
        import subprocess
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
