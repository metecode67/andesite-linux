"""Rebuilding a package must infer dependencies on the new output set."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


@unittest.skipUnless(shutil.which("cc") and shutil.which("zstd"), "needs a host C compiler and zstd")
class Soname(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-soname-fixtures.")
        cls.addClassCleanup(tmp.cleanup)
        fixtures = Path(tmp.name)
        # Real ELF binaries, with no incidental libc dependency. Driver
        # phases need a native build seed, so stage these host-compiled files
        # directly and run the production finish/scan/pack/index sequence.
        cls.fixture_lib = fixtures / "libdemo.so.1"
        cls.fixture_app = fixtures / "app"
        source = fixtures / "demo.c"
        source.write_text("int demo(void) { return 42; }\n")
        subprocess.run(["cc", "-shared", "-fPIC", "-nostdlib", "-Wl,-soname,libdemo.so.1",
                        "-o", cls.fixture_lib, source], check=True)
        source.write_text("extern int demo(void); int app(void) { return demo(); }\n")
        subprocess.run(["cc", "-shared", "-fPIC", "-nostdlib", "-Wl,--no-as-needed",
                        "-o", cls.fixture_app, source, "-L" + str(fixtures), "-l:libdemo.so.1"], check=True)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        build = self.base / "build"
        self.packages = self.base / "packages"
        paths = {n: build / n.lower() for n in ("WORK", "REPO", "SOURCES", "LOGS")}
        paths.update(PACKAGES=self.packages, LAYERS=paths["WORK"] / ".layers",
                     LOCKS=paths["WORK"] / ".locks")
        for patch in (mock.patch.multiple(a, **paths), mock.patch.dict(os.environ, ANDESITE_UNSIGNED="1")):
            patch.start()
            self.addCleanup(patch.stop)
        a.make_dirs()

        self.lib = self.base / "libdemo.so.1"
        self.app = self.base / "app"
        shutil.copyfile(self.fixture_lib, self.lib)
        shutil.copyfile(self.fixture_app, self.app)

        self.marker = self.base / "marker"
        self.marker.write_text("not a library\n")

    def build(self, name, release, main, subs=None, depends=(), subdepends=None):
        subs = subs or {}
        subdepends = subdepends or {}
        directory = self.packages / name
        directory.mkdir(parents=True, exist_ok=True)
        recipe = directory / "recipe.sh"
        recipe.write_text(f"name={name}\nversion=1\nrelease={release}\nsummary=Example\n"
                          "url=https://example.org/\nlicense=MIT\noptions=(nostrip)\n"
                          f"depends=({' '.join(depends)})\nsubpackages=({' '.join(subs)})\n"
                          "package() { :; }\n")
        with recipe.open("a") as f:
            for sub in subs:
                fn = sub.replace("-", "_")
                f.write(f"package_{fn}() {{ :; }}\n")
                f.write(f"depends_{fn}=({' '.join(subdepends.get(sub, ()))})\n")
        r = a.Recipe(name)
        b = a.Builder(r)
        b.index = a.Index()
        b.closure, _ = b.index.closure(r.depends + r.makedepends)
        b.recipe_hash = r.hash
        b.clean, b.srcdir = True, "."
        with tempfile.TemporaryDirectory(dir=a.WORK) as work:
            b.w = Path(work)
            (b.w / "src").mkdir()
            for tree, files in [(b.w / "pkg", main), *[(b.w / "subpkg" / s, fs) for s, fs in subs.items()]]:
                for src, dest in files.items():
                    path = tree / dest
                    path.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(src, path)
            with tempfile.TemporaryFile(mode="w+") as b.logf:
                b.finish()
        return a.Index().pkgs[name]

    def runtime(self):
        self.build("z-runtime", 1, {self.lib: "usr/lib/libdemo.so.1"})

    def check_dependencies(self, info, expected):
        self.assertEqual(info.get("needs"), ["libdemo.so.1"])
        self.assertEqual(info.get("depend", []), expected)
        archive = a.REPO / info["file"][0]
        meta = a.parse_info(a.read_pkginfo(archive))
        self.assertEqual(meta.get("depend", []), expected)

    def test_old_main_output_no_longer_provides_library(self):
        self.build("app", 1, {self.app: "usr/bin/app", self.lib: "usr/lib/libdemo.so.1"})
        self.runtime()
        info = self.build("app", 2, {self.app: "usr/bin/app"})
        self.check_dependencies(info, ["z-runtime"])

    def test_retired_subpackage_no_longer_provides_library(self):
        self.build("app", 1, {self.marker: "usr/share/app/marker"},
                   {"a-retired": {self.lib: "usr/lib/libdemo.so.1"}})
        self.runtime()
        info = self.build("app", 2, {self.app: "usr/bin/app"})
        self.assertNotIn("a-retired", a.Index().pkgs)
        self.check_dependencies(info, ["z-runtime"])

    def test_old_sibling_dependencies_are_not_inherited(self):
        self.runtime()
        self.build("app", 1, {self.marker: "usr/share/app/marker"},
                   {"app-data": {self.marker: "usr/share/app-data/marker"}},
                   subdepends={"app-data": ("z-runtime",)})
        info = self.build("app", 2, {self.app: "usr/bin/app"},
                          {"app-data": {self.marker: "usr/share/app-data/marker"}},
                          depends=("app-data",))
        self.check_dependencies(info, ["app-data", "z-runtime"])
        self.assertNotIn("depend", a.Index().pkgs["app-data"])

    def test_prefer_current_sibling_over_repository_providers(self):
        self.build("app", 1, {self.app: "usr/bin/app", self.lib: "usr/lib/libdemo.so.1"})
        self.runtime()
        info = self.build("app", 2, {self.app: "usr/bin/app"},
                          {"app-libs": {self.lib: "usr/lib/libdemo.so.1"}})
        self.check_dependencies(info, ["app-libs"])

    def test_missing_provider_is_not_self_dependency(self):
        self.build("app", 1, {self.app: "usr/bin/app", self.lib: "usr/lib/libdemo.so.1"})
        info = self.build("app", 2, {self.app: "usr/bin/app"})
        self.check_dependencies(info, [])


if __name__ == "__main__":
    unittest.main()
