#!/usr/bin/env python3
"""Tests of quarry against real roots in a temporary directory.

usage: test_quarry.py [unittest arguments]
QUARRY   the program under test, built with -DQUARRY_TEST for the crash tests
Install script tests need root and are skipped otherwise.
"""
import fcntl
import hashlib
import http.server
import io
import os
import random
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
from unittest import mock
from pathlib import Path

sys.dont_write_bytecode = True
TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402

QUARRY = os.environ.get("QUARRY", str(TOP / "build/test/quarry"))
sha = lambda b: hashlib.sha256(b).hexdigest()  # noqa: E731


def F(data="", mode=0o644):
    return ("f", mode, data.encode() if isinstance(data, str) else data)


def D(mode=0o755):
    return ("d", mode, None)


def L(target):
    return ("l", 0o777, target)


def H(target):
    return ("h", 0o644, target)


def tar_member(name, kind=tarfile.REGTYPE, data=b"", mode=0o644, link=""):
    t = tarfile.TarInfo(name)
    t.type, t.mode, t.linkname, t.size = kind, mode, link, len(data)
    return t, data


def write_qpk(path, members, compress=True, cut=0):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as t:
        for ti, data in members:
            t.addfile(ti, io.BytesIO(data) if ti.isreg() else None)
    out = raw.getvalue()
    if compress:
        out = subprocess.run(["zstd", "-qc"], input=out, stdout=subprocess.PIPE, check=True).stdout
    path.write_bytes(out[:-cut] if cut else out)


def make_qpk(path, name, version, files, install=None, tamper=None, info=None, **fields):
    """files: {path: F()/D()/L()/H()}; parents are added. tamper(members, manifest) may damage the result."""
    files = dict(files)
    for p in list(files):
        for up in Path(p).parents:
            if str(up) != ".":
                files.setdefault(str(up), D())
    manifest, members, size = [], [], 0
    for p in sorted(files):
        kind, mode, data = files[p]
        if kind == "f":
            manifest.append(f"f\t{mode:04o}\t{len(data)}\t{sha(data)}\t{p}")
            members.append(tar_member(p, data=data, mode=mode))
            size += len(data)
        elif kind == "d":
            manifest.append(f"d\t{mode:04o}\t0\t-\t{p}")
            members.append(tar_member(p, tarfile.DIRTYPE, mode=mode))
        elif kind == "l":
            manifest.append(f"l\t0777\t0\t-\t{p}\t{data}")
            members.append(tar_member(p, tarfile.SYMTYPE, link=data, mode=0o777))
        else:
            d = files[data][2]
            manifest.append(f"f\t{files[data][1]:04o}\t{len(d)}\t{sha(d)}\t{p}")
            members.append(tar_member(p, tarfile.LNKTYPE, link=data, mode=files[data][1]))
    if tamper:
        members, manifest = tamper(members, manifest) or (members, manifest)
    text = info or f"name = {name}\nversion = {version}\narch = x86_64\nsummary = test {name}\nsize = {size}\n"
    for k, v in fields.items():
        for x in [v] if isinstance(v, str) else v:
            text += f"{k} = {x}\n"
    head = [tar_member(".PKGINFO", data=text.encode()),
            tar_member(".FILES", data="".join(x + "\n" for x in manifest).encode())]
    if install:
        head.append(tar_member(".INSTALL", data=install.encode()))
    write_qpk(path, head + members)
    return path


class Base(unittest.TestCase):
    def setUp(self):
        self.t = Path(tempfile.mkdtemp(prefix="quarry-test."))
        self.addCleanup(shutil.rmtree, self.t, True)
        self.root, self.repo = self.t / "root", self.t / "repo"
        self.root.mkdir()
        self.repo.mkdir()
        self.q("keygen", self.t / "k.sec", self.t / "k.pub", root=False)

    def q(self, *args, ok=True, root=True, env=None, stdin=""):
        cmd = [QUARRY] + (["--root", str(self.root), "--yes", "--no-sync"] if root else []) + [str(a) for a in args]
        e = dict(os.environ, NO_COLOR="1", ASAN_OPTIONS="detect_leaks=0:exitcode=77", UBSAN_OPTIONS="halt_on_error=1:exitcode=77",
                 **(env or {}))
        r = subprocess.run(cmd, capture_output=True, text=True, env=e, input=stdin)
        self.out = r.stdout + r.stderr
        self.assertNotIn(r.returncode, (77, -11, -6), self.out)
        self.assertNotIn("runtime error", self.out)
        if ok is not None:
            self.assertEqual(r.returncode == 0, ok, f"{cmd}\n{self.out}")
        return self.out

    def pkg(self, name, version="1.0-1", files=None, **kw):
        for old in self.repo.glob(f"{name}-[0-9]*.qpk"):
            old.unlink()
        return make_qpk(self.repo / f"{name}-{version}.x86_64.qpk", name, version,
                        {f"usr/bin/{name}": F(f"{name} {version}", 0o755)} if files is None else files, **kw)

    serial = 1

    def index(self, sign=True, repo=None):
        repo = repo or self.repo
        type(self).serial += 1
        text = f"serial = {self.serial}\n"
        for q in sorted(repo.glob("*.qpk")):
            text += "\n" + andesite.read_pkginfo(q) + \
                f"file = {q.name}\ncsize = {q.stat().st_size}\nsha256 = {sha(q.read_bytes())}\n"
        (repo / "andesite.db").write_text(text)
        if sign:
            self.q("sign", self.t / "k.sec", repo / "andesite.db", repo / "andesite.db.sig", root=False)

    def r(self, *args, **kw):
        """Run with the test repository."""
        return self.q("--repo", self.repo, "--key", self.t / "k.pub", *args, **kw)

    def install(self, *names, **kw):
        self.index()
        return self.r("install", *names, **kw)

    def read(self, p):
        return (self.root / p).read_text()

    def installed(self):
        return {x.split()[0]: x.split()[1] for x in self.q("list").splitlines() if x and not x.startswith("warning")}

    def assert_clean(self):
        left = [p for p in self.root.rglob("*") if p.name.startswith(".quarry") or p.name == "journal" or p.name.endswith(".tmp~")]
        self.assertEqual(left, [])
        self.q("verify")


class Installer(Base):
    def setUp(self):
        super().setUp()
        self.lib = self.pkg("lib")
        self.pkg("base", depend="lib")
        self.extra = self.pkg("extra")
        self.pkg("cryptsetup")
        self.index()
        (self.t / "profiles").mkdir()
        (self.t / "profiles/minimal").write_text("# system\nbase # required\n")
        self.tmp = self.t / "tmp"
        self.tmp.mkdir()

    def preflight(self, expected, packages="extra", mode="disk"):
        # Stop at the first disk operation, even on a successful preflight.
        script = r"""
. "$ANDESITE_INSTALL_LIB/andesite-install"
LIB=$TEST_ROOT LOG=$TEST_ROOT/log T=$TEST_ROOT/root
REPO=file://$TEST_ROOT/repo PROFILE=minimal PACKAGES=$TEST_PACKAGES MODE=$TEST_MODE ENCRYPT=yes PROGRESS=1
quarry() { "$QUARRY" --key "$TEST_ROOT/k.pub" "$@"; }
cleanup() { :; }
# This fixture has no devices: storage validation and mounting are stubs.
# Disable automatic BIOS target inference to isolate package preflight.
BOOT_DISK=none
validate_layout() { :; }
partition_disk() { echo "partition ${INSTALL_LIST[*]}"; exit 73; }
mount_manual() { echo "mount ${INSTALL_LIST[*]}"; exit 73; }
do_install
"""
        env = dict(os.environ, ANDESITE_INSTALL_LIB=str(TOP / "src/installer"), TEST_ROOT=str(self.t),
                   TEST_PACKAGES=packages, TEST_MODE=mode, TMPDIR=str(self.tmp), QUARRY=QUARRY,
                   ASAN_OPTIONS="detect_leaks=0:exitcode=77", UBSAN_OPTIONS="halt_on_error=1:exitcode=77")
        proc = subprocess.run(["bash", "-c", script], capture_output=True, text=True, env=env, timeout=30)
        log = (self.t / "log").read_text()
        self.assertEqual(proc.returncode, expected, proc.stderr + proc.stdout + log)
        self.assertNotIn("runtime error", log)
        self.assertNotIn("AddressSanitizer", log)
        self.assertEqual(list(self.tmp.iterdir()), [])
        self.assertEqual(list(self.root.iterdir()), [])
        if expected == 1:
            self.assertIn("ERROR Package verification failed", proc.stdout)
        return proc.stdout + log

    def test_install_checks_local_archives_before_disk_operations(self):
        self.assertIn("partition base cryptsetup extra", self.preflight(73))
        self.assertIn("mount base cryptsetup extra", self.preflight(73, mode="manual"))
        self.lib.unlink()
        self.assertIn(self.lib.name, self.preflight(1))
        self.assertIn(self.lib.name, self.preflight(1, mode="manual"))

    def test_requested_packages(self):
        self.assertIn("absent", self.preflight(1, "absent"))
        self.assertIn("Expected a repository package name", self.preflight(1, "--help"))
        self.assertIn("Expected a repository package name", self.preflight(1, "extra.qpk"))
        self.extra.write_bytes(b"damaged")
        self.assertIn("does not match the repository index", self.preflight(1))


class BuildLayers(Base):
    def test_dependency_snapshot_and_layer_locks(self):
        build = self.t / "build"
        work = build / "work"
        packages = self.t / "packages"
        recipe = packages / "app"
        recipe.mkdir(parents=True)
        (recipe / "recipe.sh").write_text(
            "name=app\nversion=1\nrelease=1\ndepends=(lib)\npackage() { :; }\n")
        self.pkg("base-devel", files={})
        self.pkg("lib", "1.0-1", files={"usr/lib/lib-marker": F("old")})
        self.index(sign=False)

        with mock.patch.multiple(andesite, BUILD=build, REPO=self.repo, WORK=work,
                                 LOGS=build / "logs", SOURCES=build / "sources",
                                 LAYERS=work / ".layers", LOCKS=work / ".locks",
                                 PACKAGES=packages):
            builder = andesite.Builder(andesite.Recipe("app"))
            layer_for = andesite.layer_for

            def fetch_sources():
                # Another builder publishes a dependency during source fetch.
                # The original archive is removed by self.pkg().
                self.pkg("lib", "2.0-1", files={"usr/lib/lib-marker": F("new")})
                self.index(sign=False)
                builder.srcdir = "."

            def unpack(info):
                # A writer/collector must not be able to run while archives
                # are selected and unpacked and their use locks acquired.
                with open(andesite.LOCKS / "repo", "a") as f:
                    with self.assertRaises(BlockingIOError):
                        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return layer_for(info)

            def run(*args, **kwargs):
                info = builder.index.pkgs["lib"]
                self.assertEqual(info["version"], ["2.0-1"])
                lid = info["sha256"][0][:10]
                marker = andesite.LAYERS / lid / "usr/lib/lib-marker"
                self.assertEqual(marker.read_text(), "new")
                # Actual builds must not hold the repo lock; only layer
                # pins survive for the duration of the chroot.
                with open(andesite.LOCKS / "repo", "a") as f:
                    fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    (self.repo / andesite.DB).unlink()
                    andesite.collect_layers()
                self.assertTrue(marker.is_file())
                return 0

            with mock.patch.object(builder, "prepare_sources", side_effect=fetch_sources), \
                 mock.patch.object(andesite, "layer_for", side_effect=unpack), \
                 mock.patch.object(builder, "run", side_effect=run), \
                 mock.patch.object(builder, "finish", return_value=[]):
                self.assertEqual(builder.build(), 0)
                self.assertTrue(builder.run.called)

            # Finished builds release their layer pins.
            with andesite.lock("repo"):
                andesite.collect_layers()
            self.assertFalse(list(andesite.LAYERS.glob("*/usr/lib/lib-marker")))


class Versions(Base):
    TABLE = [("1.0", "1.0", 0), ("1.0", "1.1", -1), ("1.9", "1.10", -1), ("1.0.1", "1.0", 1), ("1.0rc1", "1.0", -1),
             ("1.0rc1", "1.0rc2", -1), ("1.0-1", "1.0-2", -1), ("1.0", "1.0-7", 0), ("2.0-1", "10.0-1", -1),
             ("9.9p1", "9.9", 1), ("9.9p1", "9.9p2", -1), ("1.1.1w", "1.1.1a", 1), ("1.0~beta", "1.0", -1),
             ("1.0beta2", "1.0", -1), ("007", "7", 0), ("20240101", "1.0", 1), ("1.0.0", "1.0", 1), ("1.0a", "1.0.1", -1),
             ("6.18.2", "6.18.10", -1), ("1_2", "1.2", 0), ("1.0pre1-3", "1.0-1", -1), ("3.0.0.r5", "3.0.0", 1)]

    def test_table(self):
        for a, b, want in self.TABLE:
            with self.subTest(a=a, b=b):
                self.assertEqual(int(self.q("vercmp", a, b, root=False)), want)
                self.assertEqual(int(self.q("vercmp", b, a, root=False)), -want)
                self.assertEqual(andesite.vercmp(a, b), want)
                self.assertEqual(andesite.vercmp(b, a), -want)


class Basics(Base):
    def test_install_query_remove(self):
        self.pkg("lib", files={"usr/lib/lib.so.1": F("elf", 0o755), "usr/lib/lib.so": L("lib.so.1")})
        self.pkg("app", files={"usr/bin/app": F("app", 0o4755), "usr/bin/app2": H("usr/bin/app"), "etc/app/x": F("x"),
                               "var/lib/app": D(0o700)}, depend=["lib>=1.0"])
        self.install("app")
        self.assertEqual(self.installed(), {"app": "1.0-1", "lib": "1.0-1"})
        st = (self.root / "usr/bin/app").stat()
        self.assertEqual((stat.S_IMODE(st.st_mode), st.st_nlink), (0o4755, 2))
        self.assertEqual(stat.S_IMODE((self.root / "var/lib/app").stat().st_mode), 0o700)
        self.assertEqual(os.readlink(self.root / "usr/lib/lib.so"), "lib.so.1")
        self.assert_clean()
        self.assertIn("app 1.0-1", self.q("owner", "/usr/bin/app"))
        self.q("owner", "/nonexistent", ok=False)
        self.assertIn("/usr/lib/lib.so.1", self.q("files", "lib"))
        self.assertEqual(self.q("list", "-e").split(), ["app", "1.0-1"])
        self.assertIn("as a dependency", self.r("info", "lib"))
        self.assertIn("Needed by     app", self.out)
        self.assertIn("app 1.0-1 [installed]", self.r("search", "TEST app"))
        self.assertIn("app needs lib>=1.0", self.q("remove", "lib", ok=False))
        self.q("remove", "app")
        self.assertFalse((self.root / "usr/bin/app").exists())
        self.assertFalse((self.root / "etc/app").exists())
        self.q("autoremove")
        self.assertEqual(self.installed(), {})
        self.assertFalse((self.root / "usr").exists())

    def test_cascade(self):
        self.pkg("a")
        self.pkg("b", depend="a")
        self.pkg("c", depend="b")
        self.install("c")
        self.q("remove", "--cascade", "a")
        self.assertEqual(self.installed(), {})

    def test_remove_with_orphans(self):
        self.pkg("lib")
        self.pkg("shared")
        self.pkg("app", depend=["lib", "shared"])
        self.pkg("other", depend="shared")
        self.pkg("old")
        self.install("app", "other", "old")
        self.q("mark", "dependency", "old")
        self.q("remove", "--autoremove", "app")
        self.assertEqual(set(self.installed()), {"other", "shared", "old"})

    def test_remove_one_of_two_that_need_each_other(self):
        """As a program and its data do, when the menu entry is with the data."""
        self.pkg("leaf")
        self.pkg("data", depend="program")
        self.pkg("program", depend=["data", "leaf"])
        self.pkg("user", depend="program")
        self.install("data")
        self.assertIn("program needs data", self.q("remove", "data", ok=False))
        self.q("remove", "--autoremove", "data")
        self.assertEqual(self.installed(), {})
        for keep in ("asked for", "needed", "an older orphan"):
            with self.subTest(keep):
                self.install("data", *({"asked for": ["program"]}.get(keep, ["user"])))
                if keep == "an older orphan":
                    self.q("mark", "dependency", "user")
                self.assertIn("program needs data", self.q("remove", "--autoremove", "data", ok=False))
                self.assertIn("leaf", self.installed())
                self.q("remove", "--cascade", "--autoremove", "data")
                self.assertEqual(self.installed(), {})

    def test_older_orphan_keeps_what_it_needs(self):
        self.pkg("leaf")
        self.pkg("app", depend="leaf")
        self.pkg("old", depend="leaf")
        self.install("app", "old")
        self.q("mark", "dependency", "old")
        self.q("remove", "--autoremove", "app")
        self.assertEqual(set(self.installed()), {"old", "leaf"})
        self.q("autoremove")
        self.assertEqual(self.installed(), {})

    def test_dependency_cycle_and_missing(self):
        self.pkg("a", depend="b")
        self.pkg("b", depend="a")
        self.pkg("c", depend="nope")
        self.install("a")
        self.assertEqual(len(self.installed()), 2)
        self.assertIn("nope", self.r("install", "c", ok=False))
        self.assertIn("no package named", self.r("install", "zzz", ok=False))
        self.assertEqual(len(self.installed()), 2)

    def test_version_constraints(self):
        self.pkg("lib", "1.5-1")
        self.pkg("new", depend="lib>=2")
        self.pkg("ok", depend="lib<2")
        self.install("new", ok=False)
        self.assertIn("lib>=2", self.out)
        self.r("install", "ok")
        self.assertIn("only version 1.5-1", self.r("install", "lib>=1.6", ok=False))

    def test_dependency_pulls_upgrade(self):
        self.pkg("lib", "1.0-1")
        self.install("lib")
        self.pkg("lib", "2.0-1")
        self.pkg("app", depend="lib>=2")
        self.install("app")
        self.assertEqual(self.installed()["lib"], "2.0-1")
        self.assertIn("lib", self.q("list", "-e"))  # the reason survives

    def test_provides(self):
        self.pkg("mta-a", provide=["mta=2.0"])
        self.pkg("mta-b", provide=["mta"])
        self.pkg("x", depend="mta")
        self.pkg("y", depend="mta>=2")
        self.install("mta-b")
        self.r("install", "x")
        self.assertNotIn("mta-a", self.installed())
        self.r("install", "y")
        self.assertIn("mta-a", self.installed())

    def test_pkgconf_supplies_its_command_version(self):
        # Use the real recipe metadata with a small payload, not an invented provider.
        recipe = andesite.Recipe("pkgconf")
        self.pkg(recipe.name, recipe.fullversion, provide=recipe.vars["provides"])
        self.pkg("consumer", depend=f"pkg-config={recipe.version}")
        self.install("consumer")
        self.assertEqual(self.installed()["pkgconf"], recipe.fullversion)
        self.r("install", f"pkg-config>{recipe.version}", ok=False)

    def test_repository_check_versioned_providers(self):
        self.pkg("a-bare", "9.0-1", provide="api")
        self.pkg("b-range", provide="api>=3")
        self.pkg("c-old", "9.0-1", provide="api=1")
        self.pkg("client", depend="api>=2")

        def check():
            return subprocess.run([sys.executable, TOP / "tools/mkrepo", "--check", self.repo],
                                  env=os.environ | {"ANDESITE_BUILD": str(self.t / "build"), "ANDESITE_UNSIGNED": "1"},
                                  capture_output=True, text=True)

        r = check()
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("client: dependency api>=2 is not in the repository", r.stdout)

        self.pkg("d-good", provide="api=2.0-3")
        self.pkg("e-good", provide="api=3.0")
        r = check()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        idx = andesite.Index(self.repo / andesite.DB)
        self.assertEqual(idx.find("api"), "a-bare")
        self.assertEqual(idx.closure(["client"]), (["d-good", "client"], []))
        self.assertEqual(idx.find("api>2.0-3"), "e-good")
        self.assertIsNone(idx.find("api>3.0"))

    def test_build_index_agrees_with_quarry_on_providers(self):
        self.pkg("early", "9.0-1", provide=["mail", "other=8"])
        self.pkg("legacy", provide="mail=1.0")
        self.pkg("modern", provide="mail=2.0-3")
        self.pkg("mail", "1.5-1")
        self.index()
        index = andesite.Index(self.repo / "andesite.db")
        for dep, name in [("mail", "mail"), ("mail<1.5", "legacy"), ("mail>=2", "modern"),
                          ("mail=2.0", "modern"), ("mail>2.0-3", None), ("mail<=0.9", None)]:
            with self.subTest(dep=dep):
                self.assertEqual(index.find(dep), name)
                self.r("--download-only", "install", dep, ok=name is not None)
                if name:
                    self.assertIn(f"  {name}-", self.out)

    def test_conflicts_and_replaces(self):
        self.pkg("a", conflict="b")
        self.pkg("b")
        self.install("a", "b", ok=False)
        self.r("install", "b")
        self.assertIn("quarry remove b", self.r("install", "a", ok=False))
        shared = {"usr/bin/tool": F("old"), "etc/tool.conf": F("default")}
        self.pkg("old", files=shared, conffile="/etc/tool.conf")
        self.install("old")
        (self.root / "etc/tool.conf").write_text("mine")
        self.pkg("new", "2.0-1", files=dict(shared, **{"usr/bin/tool": F("new")}), replace="old", conflict="old", provide="old",
                 conffile="/etc/tool.conf")
        self.pkg("user", depend="old")
        self.index()
        self.r("upgrade")
        self.assertEqual((self.read("usr/bin/tool"), self.read("etc/tool.conf")), ("new", "mine"))
        self.assertNotIn("old", self.installed())
        self.assertIn("new", self.q("list", "-e"))
        self.assert_clean()

    def test_replaced_dependency_without_provides_is_an_error(self):
        self.pkg("old")
        self.pkg("user", depend="old")
        self.install("user")
        self.pkg("new", replace="old")
        self.install("new", ok=False)
        self.assertEqual(set(self.installed()), {"old", "user"})

    def test_soname_protection(self):
        self.pkg("ssl", "1.0-1", files={"usr/lib/libssl.so.1": F("1")}, soname="libssl.so.1")
        self.pkg("app", depend="ssl", needs="libssl.so.1")
        self.install("app")
        self.pkg("ssl", "3.0-1", files={"usr/lib/libssl.so.3": F("3")}, soname="libssl.so.3")
        self.index()
        self.assertIn("libssl.so.1", self.r("upgrade", ok=False))
        self.assertEqual(self.installed()["ssl"], "1.0-1")
        self.pkg("app", "1.0-2", depend="ssl", needs="libssl.so.3")
        self.index()
        self.r("upgrade", "ssl")  # pulls the rebuilt app along
        self.assertEqual(self.installed(), {"ssl": "3.0-1", "app": "1.0-2"})
        self.assertFalse((self.root / "usr/lib/libssl.so.1").exists())

    def test_targeted_upgrade_pulls_library_and_other_consumers(self):
        self.pkg("ssl", soname="libssl.so.1")
        for name in ("app", "other"):
            self.pkg(name, depend="ssl", needs="libssl.so.1")
        self.install("app", "other")
        self.pkg("ssl", "3.0-1", soname="libssl.so.3")
        for name in ("app", "other"):
            self.pkg(name, "1.0-2", depend="ssl", needs="libssl.so.3")
        self.index()
        self.assertEqual(self.r("--dry-run", "--porcelain", "upgrade", "app").splitlines(),
                         ["upgrade\tssl\t1.0-1\t3.0-1", "upgrade\tapp\t1.0-1\t1.0-2", "upgrade\tother\t1.0-1\t1.0-2"])
        self.assertEqual(self.installed()["ssl"], "1.0-1")
        self.r("upgrade", "app")
        self.assertEqual(self.installed(), {"ssl": "3.0-1", "app": "1.0-2", "other": "1.0-2"})
        self.assertNotIn("ssl", self.q("list", "-e"))
        self.assert_clean()

    def test_install_pulls_library_through_dependency(self):
        self.pkg("ssl", soname="libssl.so.1")
        self.install("ssl")
        self.pkg("ssl", "3.0-1", soname="libssl.so.3")
        self.pkg("helper", depend="ssl")
        self.pkg("app", depend="helper", needs="libssl.so.3")
        self.install("app")
        self.assertEqual(self.installed()["ssl"], "3.0-1")
        self.assertIn("ssl", self.q("list", "-e"))
        self.assert_clean()

    def test_library_upgrade_respects_requested_version(self):
        self.pkg("ssl", soname="libssl.so.1")
        self.install("ssl")
        self.pkg("ssl", "3.0-1", soname="libssl.so.3")
        self.pkg("app", depend="ssl", needs="libssl.so.3")
        self.index()
        for args in (("ssl<2", "app"), ("app", "ssl<2")):
            self.assertIn("ssl<2", self.r("install", *args, ok=False))
        self.assertEqual(self.installed(), {"ssl": "1.0-1"})
        self.assert_clean()

    def test_missing_library_does_not_upgrade_unrelated_package(self):
        self.pkg("extra")
        self.install("extra")
        self.pkg("extra", "2.0-1", soname="libssl.so.3")
        self.pkg("app", needs="libssl.so.3")
        self.assertIn("libssl.so.3", self.install("app", ok=False))
        self.assertEqual(self.installed(), {"extra": "1.0-1"})
        self.r("install", "app", "extra")
        self.assert_clean()

    def test_new_version_still_needs_old_library(self):
        self.pkg("ssl", soname="libssl.so.1")
        self.pkg("app", depend="ssl", needs="libssl.so.1")
        self.install("app")
        self.pkg("ssl", "3.0-1", soname="libssl.so.3")
        self.pkg("app", "1.0-2", depend="ssl", needs="libssl.so.1")
        self.index()
        self.assertIn("app 1.0-2 needs libssl.so.1", self.r("upgrade", ok=False))
        self.assertEqual(self.installed(), {"ssl": "1.0-1", "app": "1.0-1"})
        self.assert_clean()

    def test_library_change_does_not_downgrade_consumer(self):
        self.pkg("ssl", soname="libssl.so.1")
        self.pkg("app", "2.0-1", depend="ssl", needs="libssl.so.1")
        self.install("app")
        self.pkg("ssl", "3.0-1", soname="libssl.so.3")
        self.pkg("app", "1.0-1", depend="ssl", needs="libssl.so.3")
        self.index()
        self.assertIn("libssl.so.1", self.r("upgrade", "ssl", ok=False))
        self.assertEqual(self.installed(), {"ssl": "1.0-1", "app": "2.0-1"})
        self.assert_clean()

    def test_local_file(self):
        self.pkg("lib")
        p = make_qpk(self.t / "l.qpk", "loc", "1-1", {"usr/bin/loc": F("x")}, depend="lib")
        self.index()
        self.r("install", p)
        self.assertEqual(set(self.installed()), {"loc", "lib"})
        q = make_qpk(self.t / "s.qpk", "solo", "1-1", {"usr/bin/solo": F("x")})
        self.q("install", q)  # no repository at all
        self.q("verify")

    def test_question(self):
        self.pkg("a")
        self.index()
        e = dict(os.environ, NO_COLOR="1", ASAN_OPTIONS="detect_leaks=0")
        for answer, there in (("n\n", False), ("", False), ("y\n", True)):
            subprocess.run([QUARRY, "--root", self.root, "--repo", self.repo, "--key", self.t / "k.pub", "install", "a"],
                           input=answer, text=True, capture_output=True, env=e)
            self.assertEqual((self.root / "usr/bin/a").exists(), there)

    def test_mark_and_reinstall(self):
        self.pkg("a")
        self.install("a")
        self.q("mark", "dependency", "a")
        self.assertEqual(self.q("list", "-e"), "")
        (self.root / "usr/bin/a").write_text("broken")
        self.assertIn("contents differ", self.q("verify", ok=False))
        self.r("--reinstall", "install", "a")
        self.q("verify")

    def test_install_reason_unchanged_until_commit(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.pkg("extra")
        self.install("app")
        before = self.read("var/lib/quarry/installed/lib/info")
        self.r("--download-only", "install", "lib")
        self.assertEqual(self.read("var/lib/quarry/installed/lib/info"), before)
        self.r("--download-only", "install", "lib", "extra")
        self.assertEqual(self.read("var/lib/quarry/installed/lib/info"), before)
        self.r("install", "lib", "missing", ok=False)
        self.assertEqual(self.read("var/lib/quarry/installed/lib/info"), before)
        self.q("--root", self.root, "--repo", self.repo, "--key", self.t / "k.pub", "install",
               "lib", "extra", root=False, stdin="n\n", ok=False)
        self.assertIn("cancelled", self.out)
        self.assertEqual(self.read("var/lib/quarry/installed/lib/info"), before)
        (self.root / "usr/bin/extra").write_text("mine")
        self.r("install", "lib", "extra", ok=False)
        self.assertIn("file conflicts", self.out)
        self.assertEqual(self.read("var/lib/quarry/installed/lib/info"), before)
        self.q("remove", "--autoremove", "app")
        self.assertEqual(self.installed(), {})

    def test_promote_dependency(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.pkg("extra")
        self.install("app")
        self.r("install", "lib")
        self.assertIn("lib", self.q("list", "-e"))
        self.q("mark", "dependency", "lib")
        self.r("install", "lib", "extra")
        self.q("remove", "--autoremove", "app")
        self.assertEqual(set(self.installed()), {"lib", "extra"})

    def test_promote_replaced_dependency(self):
        self.pkg("old")
        self.pkg("app", depend="old")
        self.install("app")
        self.pkg("replacement", replace="old", provide="old")
        self.pkg("extra", depend="replacement")
        self.install("old", "extra")
        self.assertNotIn("old", self.installed())
        self.assertIn("replacement", self.q("list", "-e"))
        self.assert_clean()

    def test_mark_validates_all_targets(self):
        self.pkg("app")
        self.install("app")
        self.q("mark", "dependency", "app", "missing", ok=False)
        self.assertIn("app", self.q("list", "-e"))

    def test_verify_directories(self):
        self.pkg("a", files={"var/lib/private": D(0o700)})
        self.install("a")
        self.q("verify", "a")
        (self.root / "var/lib/private").chmod(0o755)
        self.assertIn("/var/lib/private: mode differs", self.q("verify", "a", ok=False))

    def test_verify_stricter_directories(self):
        # A running system: /proc is 0555, and two packages share a directory that one of them wants private.
        self.pkg("a", files={"proc": D(), "var/lib/shared": D(), "tmp": D(0o1777)})
        self.pkg("b", files={"var/lib/shared": D(0o700)})
        self.install("a", "b")
        (self.root / "proc").chmod(0o555)
        self.assertEqual((self.root / "var/lib/shared").stat().st_mode & 0o7777, 0o700)
        self.assertIn("0 problems", self.q("verify"))
        (self.root / "tmp").chmod(0o777)
        self.assertIn("/tmp: mode differs", self.q("verify", ok=False))

    def test_verify_ignores_the_mode_of_a_mounted_file_system(self):
        self.pkg("a", files={"srv": D()})
        self.install("a")
        r = subprocess.run(["mount", "-t", "tmpfs", "-o", "mode=0777", "none", str(self.root / "srv")], stderr=subprocess.PIPE)
        if r.returncode:
            self.skipTest("cannot mount here")
        self.addCleanup(subprocess.run, ["umount", str(self.root / "srv")], check=True)
        self.assertIn("0 problems", self.q("verify"))

    def test_verify(self):
        self.pkg("a", files={"usr/bin/a": F("a", 0o755), "usr/bin/b": L("a"), "etc/a": F("a")}, conffile="/etc/a")
        self.install("a")
        (self.root / "etc/a").write_text("changed")
        self.assertIn("configuration file", self.q("verify"))
        (self.root / "usr/bin/a").chmod(0o777)
        self.assertIn("mode differs", self.q("verify", "a", ok=False))
        (self.root / "usr/bin/a").unlink()
        (self.root / "usr/bin/b").unlink()
        (self.root / "usr/bin/b").symlink_to("c")
        self.q("verify", ok=False)
        self.assertIn("missing", self.out)
        self.assertIn("points elsewhere", self.out)

    def test_checksums(self):
        # Every length around the block size, and one that is read in several pieces.
        # With and without the processor's own SHA-256; make_qpk has Python's.
        sizes = [*range(200), 65535, 65536, 300001]
        data = random.Random(1).randbytes(max(sizes))
        self.pkg("a", files={f"usr/a/{n}": F(data[:n]) for n in sizes})
        self.index()
        for i, env in enumerate(({}, {"QUARRY_PORTABLE_SHA": "1"})):
            self.r("--reinstall", "install", "a", env=env)
            self.assertIn("0 problems", self.q("verify", env=env))
            (self.root / "usr/a/300001").write_bytes(data[1:300002 - i])
            self.assertIn("contents differ", self.q("verify", env=env, ok=False))

    def test_installed_database_must_be_readable(self):
        # An uninitialised root is empty, but an invalid inventory is not.
        record_dir = self.root / "var/lib/quarry/installed"
        self.assertIn("0 packages checked", self.q("verify"))
        self.assertFalse(record_dir.exists())
        record_dir.parent.mkdir(parents=True, exist_ok=True)
        record_dir.write_text("not a directory")
        self.assertIn("/var/lib/quarry/installed", self.q("verify", ok=False))
        self.assertIn("/var/lib/quarry/installed", self.q("list", ok=False))
        self.assertEqual(record_dir.read_text(), "not a directory")
        record_dir.unlink()
        record_dir.symlink_to("offline-inventory")
        self.assertIn("/var/lib/quarry/installed", self.q("verify", ok=False))
        self.assertTrue(record_dir.is_symlink())

    def test_unreadable_inventory_stops_before_install(self):
        record_dir = self.root / "var/lib/quarry/installed"
        record_dir.parent.mkdir(parents=True)
        record_dir.write_text("not a directory")
        self.pkg("app")
        self.index()
        self.r("install", "app", ok=False)
        self.assertFalse((self.root / "usr/bin/app").exists())
        self.assertFalse((record_dir.parent / "journal").exists())
        self.assertEqual(record_dir.read_text(), "not a directory")

    def test_long_names(self):
        long = "usr/share/" + "d" * 120 + "/" + "f" * 200
        self.pkg("a", files={long: F("x"), "usr/l": L("t" * 300)})
        self.install("a")
        self.assertEqual(self.read(long), "x")
        self.assert_clean()

    def test_config_files(self):
        self.pkg("a")
        self.index()
        (self.root / "etc/quarry.d").mkdir(parents=True)
        (self.root / "usr/share/quarry/keys").mkdir(parents=True)
        shutil.copy(self.t / "k.pub", self.root / "usr/share/quarry/keys/test.pub")
        (self.root / "etc/quarry.d/main.repo").write_text(f"# main\nurl = file://{self.repo}/\n")
        (self.root / "etc/quarry.d/off.repo").write_text("url = file:///nonexistent\nenabled = no\n")
        self.q("sync")
        self.q("install", "a")
        self.assertIn("a 1.0-1 [installed]", self.q("list", "-r"))
        (self.root / "etc/quarry.d/main.repo").write_text("nonsense\n")
        self.assertIn("main.repo:1", self.q("list", ok=False))

    def test_repository_priority_for_versioned_requests(self):
        # An older local override must not be silently replaced with the
        # shadowed upstream copy just because a request has a version bound.
        upstream = self.t / "upstream"
        upstream.mkdir()
        shutil.move(self.pkg("lib", "2-1"), upstream)
        shutil.move(self.pkg("app", depend="lib>=2"), upstream)
        self.pkg("lib", "1-1")
        self.index(repo=upstream)
        self.index()
        conf = self.root / "etc/quarry.d"
        conf.mkdir(parents=True)
        (conf / "upstream.repo").write_text(f"url = file://{upstream}\n")
        local = conf / "00-local.repo"
        local.write_text(f"url = file://{self.repo}\n")
        self.q("--key", self.t / "k.pub", "sync")

        self.q("install", "lib>=2", ok=False)
        self.assertIn("lib>=2", self.q("install", "app", ok=False))
        self.assertEqual(self.installed(), {})
        self.q("install", "lib")
        self.assertEqual(self.installed(), {"lib": "1-1"})

        # Removing the override exposes the already synced upstream copy.
        local.unlink()
        self.q("install", "app")
        self.assertEqual(self.installed(), {"app": "1.0-1", "lib": "2-1"})


class Preview(Base):
    def snapshot(self):
        return {str(p.relative_to(self.root)): (p.stat().st_mtime_ns, p.read_bytes() if p.is_file() else None)
                for p in self.root.rglob("*")}

    def test_install(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.index()
        out = self.r("--dry-run", "install", "app")
        self.assertIn("Install (2)", out)
        self.assertIn("Disk space", out)
        self.assertNotIn("Proceed?", out)
        self.assertEqual(self.r("--porcelain", "--dry-run", "install", "app").splitlines(),
                         ["install\tlib\t-\t1.0-1", "install\tapp\t-\t1.0-1"])
        self.r("--dry-run", "install", "missing", ok=False)
        self.assertEqual(self.snapshot(), {})

    def test_preview_without_yes_and_local_files(self):
        archive = self.pkg("app")
        plan = self.q("--root", self.root, "--dry-run", "install", archive, root=False)
        self.assertIn("Install (1)", plan)
        self.assertNotIn("Proceed?", plan)
        self.assertEqual(self.snapshot(), {})

    def test_partial_refresh_keeps_fresh_and_cached_indexes(self):
        other = self.t / "other"
        other.mkdir()
        shutil.move(self.pkg("dependency"), other)
        self.index(repo=other)
        self.pkg("app", depend="dependency")
        self.index()
        conf = self.root / "etc/quarry.d"
        conf.mkdir(parents=True)
        (conf / "other.repo").write_text(f"url = {other}\n")
        (conf / "main.repo").write_text(f"url = {self.repo}\n")
        args = ["--key", self.t / "k.pub"]
        self.q(*args, "sync")
        self.q("install", "app")
        self.pkg("app", "2.0-1", depend="dependency")
        self.index()
        (other / "andesite.db").unlink()
        before = self.snapshot()
        result = self.q(*args, "--dry-run", "upgrade")
        self.assertIn("cannot fetch", result)
        self.assertIn("app 1.0-1 -> 2.0-1", result)
        self.assertEqual(self.snapshot(), before)
        self.assertNotIn("Upgrade (", self.q("--dry-run", "--no-refresh", "upgrade"))
        self.q(*args, "upgrade")
        self.assertEqual(self.installed(), {"app": "2.0-1", "dependency": "1.0-1"})

    def test_install_from_host_repository_definitions(self):
        self.pkg("app")
        self.index()
        repos = self.t / "host repos"
        repos.mkdir()
        (repos / "main.repo").write_text(f"url = {self.repo}\n")
        (repos / "disabled.repo").write_text("enabled = no\n")
        args = ["--repo-dir", repos, "--key", self.t / "k.pub"]
        self.assertIn("Install (1)", self.q(*args, "--dry-run", "install", "app"))
        self.r("--repo-dir", repos, "install", "app", ok=False)
        self.q("--repo-dir", self.t / "missing", "install", "app", ok=False)
        self.q(*args, "sync", ok=False)
        self.assertEqual(self.snapshot(), {})
        self.q(*args, "install", "app")
        self.assertEqual(self.installed(), {"app": "1.0-1"})
        self.assertFalse((self.root / "etc/quarry.d").exists())
        self.assertFalse((self.root / "var/lib/quarry/repos/main.db").exists())

    def test_host_indexes_are_isolated_from_target_cache(self):
        self.pkg("original")
        self.index()
        conf = self.root / "etc/quarry.d"
        conf.mkdir(parents=True)
        (conf / "main.repo").write_text(f"url = {self.repo}\n")
        self.q("--key", self.t / "k.pub", "sync")
        cached = self.root / "var/lib/quarry/repos/main.db"
        data = cached.read_bytes()
        self.pkg("new")
        self.index()
        host = self.t / "host"
        host.mkdir()
        (host / "main.repo").write_text(f"url = {self.repo}\n")
        args = ["--repo-dir", host, "--key", self.t / "k.pub"]
        self.q(*args, "install", "new")
        self.assertEqual(cached.read_bytes(), data)
        self.assertNotIn("new", self.q("list", "-r"))
        (self.repo / "andesite.db.sig").unlink()
        self.q(*args, "--dry-run", "install", "original", ok=False)
        (self.repo / "andesite.db").unlink()
        self.q(*args, "--dry-run", "install", "original", ok=False)

    def test_verify_index(self):
        self.pkg("app")
        self.index(sign=False)
        self.assertIn("no signature", self.r("--dry-run", "install", "app", ok=False))
        self.assertEqual(self.snapshot(), {})

    def test_upgrade_and_removal(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.install("app")
        self.pkg("lib", "2.0-1")
        self.index()
        before = self.snapshot()
        self.assertEqual(self.r("--dry-run", "--porcelain", "upgrade"), "upgrade\tlib\t1.0-1\t2.0-1\n")
        self.assertEqual(self.q("--dry-run", "--porcelain", "remove", "--autoremove", "app").splitlines(),
                         ["remove\tapp\t1.0-1\t-", "remove\tlib\t1.0-1\t-"])
        self.q("--dry-run", "remove", "lib", ok=False)
        self.assertEqual(self.snapshot(), before)
        self.q("remove", "app")
        before = self.snapshot()
        self.assertEqual(self.q("--dry-run", "--porcelain", "autoremove"), "remove\tlib\t1.0-1\t-\n")
        self.assertEqual(self.snapshot(), before)

    def test_explicit_and_no_changes(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.pkg("extra")
        self.install("app")
        before = self.snapshot()
        self.assertEqual(self.r("--dry-run", "--porcelain", "install", "lib"), "explicit\tlib\t1.0-1\t1.0-1\n")
        self.assertEqual(self.r("--dry-run", "--porcelain", "install", "lib", "extra").splitlines(),
                         ["explicit\tlib\t1.0-1\t1.0-1", "install\textra\t-\t1.0-1"])
        self.assertEqual(self.r("--dry-run", "--porcelain", "install", "app"), "")
        self.assertEqual(self.snapshot(), before)

    def test_reject_unsupported_commands(self):
        for command in (["sync"], ["mark", "explicit", "app"], ["clean"], ["--download-only", "install", "app"]):
            self.assertIn("--dry-run", self.q("--dry-run", *command, ok=False))
        self.assertEqual(self.snapshot(), {})


class Porcelain(Base):
    def records(self, *args):
        return [andesite.parse_info(x) for x in self.r("--porcelain", *args).split("\n\n") if "name = " in x]

    def test_records_and_provides(self):
        self.pkg("a", command=["a", "a2"], app="a.desktop\tApp A\tDoes things\tUtility;GTK\ticon-a")
        self.pkg("b", "1-1")
        self.install("a", "b")
        self.pkg("b", "2-1")
        self.pkg("c", command="cc")
        self.index()
        self.r("sync")
        r = {x["name"][0]: x for x in self.records("list")}
        self.assertEqual(r["a"]["app"], ["a.desktop\tApp A\tDoes things\tUtility;GTK\ticon-a"])
        self.assertEqual((r["b"]["installed"], r["b"]["update"]), (["1-1"], ["2-1"]))
        self.assertNotIn("installed", r["c"])
        self.assertEqual(self.r("--porcelain", "provides", "cc"), "c\n")
        self.assertIn("a [installed]", self.r("provides", "a2"))
        self.r("provides", "nothing", ok=False)
        f = make_qpk(self.t / "l.qpk", "loc", "1-1", {"usr/bin/loc": F("x")})
        self.assertEqual(self.records("info", f)[0]["name"], ["loc"])
        self.assertIn("Installed     no", self.r("info", f))

    def test_list_filters(self):
        self.pkg("lib")
        self.pkg("app", depend="lib")
        self.pkg("extra")
        self.install("app")
        self.assertEqual([x["name"][0] for x in self.records("list")], ["app", "lib", "extra"])
        self.assertEqual([x["name"][0] for x in self.records("list", "-e")], ["app"])
        self.assertEqual(self.records("list", "-u"), [])
        r = {x["name"][0]: x for x in self.records("list", "-r")}
        self.assertEqual(sorted(r), ["app", "extra", "lib"])
        self.assertEqual(r["app"]["installed"], ["1.0-1"])
        self.pkg("app", "2.0-1", depend="lib")
        self.index()
        self.r("sync")
        u = self.records("list", "-u")
        self.assertEqual([(x["name"][0], x["version"][0], x["update"][0]) for x in u], [("app", "1.0-1", "2.0-1")])

    def test_progress(self):
        for n in "abc":
            self.pkg(n)
        self.index()
        lines = [x.split("\t") for x in self.r("--porcelain", "install", "a", "b", "c").splitlines()]
        self.assertTrue(all(x[0] == "progress" and len(x) == 4 for x in lines), lines)
        pct = [float(x[1]) for x in lines]
        self.assertEqual(pct, sorted(pct))
        self.assertEqual([x[2] for x in lines], sorted((x[2] for x in lines), reverse=True))  # cancellable, then not


class Upgrades(Base):
    def test_disk_space_counts_what_is_replaced(self):
        v = os.statvfs(self.t)
        size = lambda share: f"name = {{}}\nversion = {{}}\nsize = {int(v.f_bavail * v.f_frsize * share)}\n"  # noqa: E731
        big = {n: size(0.4) for n in "abc"}
        for n in "abc":
            self.pkg(n, "1-1", info=big[n].format(n, "1-1"))
            self.install(n)
        for n in "abc":
            self.pkg(n, "2-1", info=big[n].format(n, "2-1"))
        self.index()
        self.r("upgrade")  # one after the other: 0.4 of the free space, not 1.2
        self.pkg("d", info=size(0.7).format("d", "1.0-1"))
        self.pkg("e", info=size(0.7).format("e", "1.0-1"))
        self.assertIn("not enough disk space", self.install("d", "e", ok=False))

    def test_upgrade_removes_old_files(self):
        self.pkg("a", "1.0-1", files={"usr/lib/a/old": F("1"), "usr/lib/a/both": F("1"), "usr/lib/gone/x": F("1")})
        self.install("a")
        self.pkg("a", "1.1-1", files={"usr/lib/a/new": F("2"), "usr/lib/a/both": F("2")})
        self.index()
        self.assertIn("1.0-1 -> 1.1-1", self.r("upgrade"))
        self.assertEqual(sorted(p.name for p in (self.root / "usr/lib/a").iterdir()), ["both", "new"])
        self.assertFalse((self.root / "usr/lib/gone").exists())
        self.assertEqual(self.read("usr/lib/a/both"), "2")
        self.assert_clean()
        self.assertIn("nothing to do", self.r("upgrade"))

    def test_file_moves_between_packages(self):
        for first, second in (("a", "b"), ("b", "a")):
            with self.subTest(first=first):
                self.pkg(first, "1.0-1", files={"usr/bin/tool": F("1"), f"usr/bin/{first}": F("")})
                self.pkg(second, "1.0-1", files={f"usr/bin/{second}": F("")})
                self.install("a", "b")
                self.pkg(first, "2.0-1", files={f"usr/bin/{first}": F("")})
                self.pkg(second, "2.0-1", files={"usr/bin/tool": F("2"), f"usr/bin/{second}": F("")})
                self.index()
                self.r("upgrade")
                self.assertEqual(self.read("usr/bin/tool"), "2")
                self.assert_clean()
                self.q("remove", "a", "b")

    def test_shared_directories(self):
        for n in "abc":
            self.pkg(n, files={"usr/share/x": D(), f"usr/share/x/{n}": F(n), f"usr/share/{n}/f": F(n)})
        self.install("a", "b", "c")
        self.pkg("a", "2.0-1", files={"usr/share/x/a2": F("a")})
        self.pkg("b", "2.0-1", files={"usr/share/b/f": F("b")})
        self.index()
        self.r("upgrade")
        self.assertEqual(sorted(str(p.relative_to(self.root / "usr/share")) for p in (self.root / "usr/share").rglob("*")),
                         ["b", "b/f", "c", "c/f", "x", "x/a2", "x/c"])
        self.assert_clean()
        self.q("remove", "a", "c")
        self.assertEqual([p.name for p in (self.root / "usr/share").iterdir()], ["b"])
        self.q("remove", "b")
        self.assertFalse((self.root / "usr").exists())

    def test_link_becomes_directory(self):
        self.pkg("a", "1-1", files={"usr/lib/a-1/x": F("1"), "usr/lib/a-1/y": F("1"), "usr/lib/a": L("a-1")})
        self.install("a")
        self.pkg("a", "2-1", files={"usr/lib/a/x": F("2"), "usr/lib/a/z": F("2")})
        self.index()
        self.r("upgrade")
        self.assertEqual((self.read("usr/lib/a/x"), self.read("usr/lib/a/z")), ("2", "2"))
        self.assertFalse((self.root / "usr/lib/a/y").exists())
        self.assert_clean()

    def test_conffile_moves_between_packages(self):
        # Which of the two comes first in the transaction must not matter.
        for first, second in (("a", "b"), ("b", "a")):
            for edited, new, want in ((False, "one", {"x.conf": "one"}), (False, "two", {"x.conf": "two"}),
                                      (True, "one", {"x.conf": "mine"}), (True, "two", {"x.conf": "mine", "x.conf.new": "two"})):
                with self.subTest(first=first, edited=edited, new=new):
                    shutil.rmtree(self.root)
                    self.root.mkdir()
                    self.pkg(first, "1-1", files={"etc/x.conf": F("one"), f"usr/bin/{first}": F("")}, conffile="/etc/x.conf")
                    self.pkg(second, "1-1")
                    self.install("a", "b")
                    if edited:
                        (self.root / "etc/x.conf").write_text("mine")
                    self.pkg(first, "2-1")
                    self.pkg(second, "2-1", files={"etc/x.conf": F(new)}, conffile="/etc/x.conf")
                    self.index()
                    self.r("upgrade")
                    self.assertEqual({p.name: p.read_text() for p in (self.root / "etc").iterdir()}, want)

    def test_moving_file_is_never_missing(self):
        for point in ("renamed", "recorded"):  # of a, which comes first
            with self.subTest(point=point):
                shutil.rmtree(self.root)
                self.root.mkdir()
                self.pkg("a", "1-1", files={"usr/lib/x.so": F("1"), "usr/bin/a": F("")})
                self.pkg("b", "1-1", files={"usr/bin/b": F("")})
                self.install("a", "b")
                self.pkg("a", "2-1", files={"usr/bin/a": F("")})
                self.pkg("b", "2-1", files={"usr/lib/x.so": F("2"), "usr/bin/b": F("")})
                self.pkg("c")
                self.index()
                self.r("upgrade", ok=None, env={"QUARRY_CRASH": point})
                self.assertEqual(self.read("usr/lib/x.so"), "1")
                self.r("install", "c")
                self.assertEqual(self.installed(), {"a": "2-1", "b": "1-1", "c": "1.0-1"})
                self.assertEqual(self.read("usr/lib/x.so"), "1")
                self.r("upgrade")
                self.assertEqual(self.read("usr/lib/x.so"), "2")
                self.assertFalse((self.root / "var/lib/quarry/moving").exists())
                self.assert_clean()

    def test_file_is_no_longer_a_conffile(self):
        self.pkg("a", "1-1", files={"etc/a": F("1"), "etc/b": F("1")}, conffile=["/etc/a", "/etc/b"])
        self.install("a")
        (self.root / "etc/a").write_text("mine")
        self.pkg("a", "2-1", files={"etc/a": F("2"), "etc/b": F("2")})
        self.index()
        self.r("upgrade")
        self.assertEqual({p.name: p.read_text() for p in (self.root / "etc").iterdir()},
                         {"a": "2", "a.saved": "mine", "b": "2"})

    def test_hardlinks_upgrade(self):
        for v in ("1-1", "2-1", "3-1"):
            self.pkg("a", v, files={"usr/bin/a": F(v), "usr/bin/b": H("usr/bin/a"), "usr/bin/c": H("usr/bin/a")})
            self.install("a") if v == "1-1" else (self.index(), self.r("upgrade"))
            self.assertEqual((self.root / "usr/bin/c").stat().st_nlink, 3)
            self.assert_clean()

    def test_conffiles(self):
        def step(version, content):
            self.pkg("a", version, files={"etc/a.conf": F(content)}, conffile="/etc/a.conf")
            self.index()
            self.r("upgrade" if self.installed() else "install", *([] if self.installed() else ["a"]))
            return sorted(p.name for p in (self.root / "etc").glob("a.conf*"))
        conf = self.root / "etc/a.conf"
        step("1-1", "one")
        self.assertEqual(step("2-1", "two"), ["a.conf"])     # untouched: replaced
        self.assertEqual(conf.read_text(), "two")
        conf.write_text("mine")
        self.assertEqual(step("3-1", "two"), ["a.conf"])     # changed here, not upstream: kept
        self.assertEqual(conf.read_text(), "mine")
        self.assertEqual(step("4-1", "four"), ["a.conf", "a.conf.new"])
        self.assertEqual((conf.read_text(), self.read("etc/a.conf.new")), ("mine", "four"))
        (self.root / "etc/a.conf.new").unlink()
        conf.write_text("five")
        self.assertEqual(step("5-1", "five"), ["a.conf"])    # same change on both sides
        conf.unlink()
        self.assertEqual(step("6-1", "five"), [])            # deletion respected
        self.assertEqual(step("7-1", "seven"), ["a.conf.new"])
        conf.write_text("mine")
        self.q("remove", "a")
        self.assertEqual(self.read("etc/a.conf.saved"), "mine")

    def test_conffile_exists_before_install(self):
        (self.root / "etc").mkdir()
        (self.root / "etc/a.conf").write_text("admin")
        self.pkg("a", files={"etc/a.conf": F("default")}, conffile="/etc/a.conf")
        self.install("a")
        self.assertEqual((self.read("etc/a.conf"), self.read("etc/a.conf.new")), ("admin", "default"))

    def test_admin_symlinked_directory(self):
        (self.root / "data").mkdir()
        (self.root / "opt").symlink_to("/data")  # absolute, inside the root
        self.pkg("a", files={"opt/a/file": F("x")})
        self.install("a")
        self.assertEqual(self.read("data/a/file"), "x")
        self.q("verify")
        self.q("remove", "a")
        self.assertEqual(list((self.root / "data").iterdir()), [])
        self.assertTrue((self.root / "opt").is_symlink())


class FileConflicts(Base):
    def snapshot(self):
        return sorted((str(p), p.read_bytes() if p.is_file() else None) for p in self.root.rglob("*")
                      if "var/lib/quarry" not in str(p))

    def test_between_new_packages(self):
        self.pkg("a", files={"usr/bin/x": F("a")})
        self.pkg("b", files={"usr/bin/x": F("b")})
        before = self.snapshot()
        self.assertIn("both a and b", self.install("a", "b", ok=False))
        self.assertEqual([x for x in self.snapshot() if "/var" not in x[0]], before)
        self.assertEqual(self.installed(), {})

    def test_with_installed_and_unowned(self):
        self.pkg("a", files={"usr/bin/x": F("a")})
        self.pkg("b", files={"usr/bin/x": F("b"), "usr/bin/b": F("b")})
        self.install("a")
        before = self.snapshot()
        self.assertIn("belongs to a", self.r("install", "b", ok=False))
        self.assertEqual(self.snapshot(), before)
        self.q("remove", "a")
        (self.root / "usr/bin").mkdir(parents=True)
        (self.root / "usr/bin/x").write_text("local")
        self.assertIn("belongs to no package", self.r("install", "b", ok=False))
        self.assertEqual(self.read("usr/bin/x"), "local")
        self.r("--overwrite", "install", "b")
        self.assertEqual(self.read("usr/bin/x"), "b")

    def test_through_symlinked_directory(self):
        self.pkg("base", files={"bin": L("usr/bin"), "usr/bin/x": F("base")})
        self.install("base")
        self.pkg("b", files={"bin/x": F("b")})
        self.assertIn("belongs to base", self.install("b", ok=False))

    def test_directory_versus_file(self):
        (self.root / "usr/x").mkdir(parents=True)
        self.pkg("a", files={"usr/x": F("a")})
        self.install("a", ok=False)
        self.pkg("a", files={"usr/x/y": F("a")})
        shutil.rmtree(self.root / "usr/x")
        (self.root / "usr/x").write_text("file")
        self.install("a", ok=False)
        self.assertEqual(self.read("usr/x"), "file")


class Trust(Base):
    def test_failed_refresh_without_an_index_is_not_an_empty_upgrade(self):
        self.pkg("app")
        self.install("app")
        conf = self.root / "etc/quarry.d"
        conf.mkdir(parents=True)
        (conf / "main.repo").write_text(f"url = {self.repo}\n")
        (self.repo / "andesite.db").unlink()
        for flags in ([], ["--dry-run"], ["--porcelain"]):
            with self.subTest(flags=flags):
                out = self.q(*flags, "upgrade", ok=False)
                self.assertIn("cannot fetch", out)
                self.assertNotIn("nothing to do", out)
        self.assertEqual(self.installed(), {"app": "1.0-1"})

    def test_failed_one_off_queries_do_not_report_local_results(self):
        self.pkg("app")
        self.install("app")
        (self.repo / "andesite.db").unlink()
        for query in (["list", "-r"], ["--porcelain", "list"], ["info", "app"]):
            with self.subTest(query=query):
                out = self.r(*query, ok=False)
                self.assertIn("cannot fetch", out)
                self.assertNotIn("1.0-1", out)
        self.assertIn("1.0-1", self.q("info", "app"))

    def test_one_off_repo_queries_use_that_repository(self):
        r1, r2 = self.t / "r1", self.t / "r2"
        r1.mkdir()
        r2.mkdir()
        make_qpk(r1 / "one-1.0-1.x86_64.qpk", "one", "1.0-1", {"usr/bin/one": F("one")})
        make_qpk(r2 / "two-1.0-1.x86_64.qpk", "two", "1.0-1", {"usr/bin/two": F("two")})
        self.index(repo=r1)
        self.index(repo=r2)
        key = self.t / "k.pub"
        self.q("--repo", r1, "--key", key, "sync")
        self.assertIn("Name          one", self.q("--repo", r1, "--key", key, "info", "one"))
        self.assertIn("Name          two", self.q("--repo", r2, "--key", key, "info", "two"))
        self.assertIn("two 1.0-1", self.q("--repo", r2, "--key", key, "search", "two"))
        self.assertIn("two 1.0-1", self.q("--repo", r2, "--key", key, "list", "-r"))
        self.assertIn("no package named 'two'", self.q("--repo", r1, "--key", key, "info", "two", ok=False))
        self.assertFalse((self.root / "var/lib/quarry/repos/cmdline.db").exists())

    def test_unsigned_and_bad_signatures(self):
        self.pkg("a")
        self.index(sign=False)
        self.assertIn("no signature", self.r("install", "a", ok=False))
        self.r("--allow-unsigned", "install", "a")
        self.q("remove", "a")
        self.index()
        db = self.repo / "andesite.db"
        db.write_text(db.read_text().replace("test a", "evil a"))
        self.assertIn("BAD SIGNATURE", self.r("install", "a", ok=False))
        self.index()
        self.q("keygen", self.t / "o.sec", self.t / "o.pub", root=False)
        self.assertIn("BAD SIGNATURE", self.q("--repo", self.repo, "--key", self.t / "o.pub", "install", "a", ok=False))
        self.assertIn("no trusted keys", self.q("--repo", self.repo, "install", "a", ok=False)
                      if not Path("/usr/share/quarry/keys").exists() else "no trusted keys")
        for junk in ("", "quarry-signature-1 ", "quarry-signature-1 " + "0" * 16 + " " + "zz" * 64, "x" * 5000):
            (self.repo / "andesite.db.sig").write_text(junk)
            self.r("install", "a", ok=False)
        self.assertEqual(self.installed(), {})

    def test_known_signature(self):
        # RFC 8032, section 7.1, test 3
        (self.t / "rfc.sec").write_text("quarry-secret-key-1 c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7\n")
        (self.t / "m").write_bytes(b"\xaf\x82")
        self.q("sign", self.t / "rfc.sec", self.t / "m", self.t / "m.sig", root=False)
        self.assertIn("6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
                      (self.t / "m.sig").read_text())

    def test_wrong_package_contents(self):
        p = self.pkg("a")
        self.index()
        p.write_bytes(p.read_bytes() + b"x")
        self.assertIn("does not match", self.r("install", "a", ok=False))
        q = self.pkg("a")
        self.pkg("b")
        self.index()
        # A signed index naming a package that is really something else.
        db = self.repo / "andesite.db"
        db.write_text(db.read_text().replace("name = a\n", "name = c\n").replace("test a", "test c"))
        self.q("sign", self.t / "k.sec", db, self.repo / "andesite.db.sig", root=False)
        self.assertIn("expected c", self.r("install", "c", ok=False))
        self.assertTrue(q.exists())

    def test_index_path_escape(self):
        self.pkg("a")
        self.index()
        db = self.repo / "andesite.db"
        for bad in ("../a.qpk", "/etc/a.qpk", ".a.qpk", "a.txt"):
            text = "".join(f"file = {bad}\n" if x.startswith("file = ") else x + "\n" for x in db.read_text().splitlines())
            (self.repo / "andesite.db").write_text(text)
            self.q("sign", self.t / "k.sec", db, self.repo / "andesite.db.sig", root=False)
            self.assertIn("bad entry", self.r("install", "a", ok=False))

    def test_rollback(self):
        self.pkg("a")
        self.index()
        (self.root / "etc/quarry.d").mkdir(parents=True)
        (self.root / "etc/quarry.d/main.repo").write_text(f"url = file://{self.repo}\n")
        self.q("--key", self.t / "k.pub", "sync")
        self.q("install", "a")
        old = {f: (self.repo / f).read_bytes() for f in ("andesite.db", "andesite.db.sig")}
        self.pkg("a", "2.0-1")
        self.index()
        self.q("--key", self.t / "k.pub", "sync")
        for f, data in old.items():
            (self.repo / f).write_bytes(data)
        plan = self.q("--key", self.t / "k.pub", "--dry-run", "upgrade")
        self.assertIn("older index", plan)
        self.assertIn("a 1.0-1 -> 2.0-1", plan)
        self.assertIn("older index", self.q("--key", self.t / "k.pub", "sync", ok=False))
        self.assertIn("a 2.0-1", self.q("list", "-r"))


class Foreign(Base):
    """Packages made from those of another distribution, see docs/foreign.md."""
    def setUp(self):
        super().setUp()
        self.made = self.t / "made"
        self.made.mkdir()
        self.calls = self.t / "calls"
        self.helper = self.t / "helper"
        self.say("exit 0")
        (self.root / "etc/quarry.d").mkdir(parents=True)
        (self.root / "usr/share/quarry/keys").mkdir(parents=True)
        shutil.copy(self.t / "k.pub", self.root / "usr/share/quarry/keys/k.pub")
        (self.root / "etc/quarry.d/a.repo").write_text(f"url = file://{self.repo}\n")
        self.conf()
        self.pkg("native")
        self.index()

    def conf(self, extra="", **kw):
        keys = dict(url=f"file://{self.made}", signature="optional", foreign="deb", helper=self.helper) | kw
        (self.root / "etc/quarry.d/z.repo").write_text("".join(f"{k} = {v}\n" for k, v in keys.items() if v) + extra)

    def say(self, script):
        self.helper.write_text(f'#!/bin/sh\necho "$@" >> {self.calls}\n{script}\n')
        self.helper.chmod(0o755)

    def made_pkg(self, name, files=None, version="1.0-1", **kw):
        make_qpk(self.made / f"{name}-{version}.x86_64.qpk", name, version,
                 {f"usr/bin/{name}": F(f"{name} {version}", 0o755)} if files is None else files, **kw)
        self.index(sign=False, repo=self.made)

    def refused(self, files=None, why="a package from deb cannot", **kw):
        shutil.rmtree(self.made)
        self.made.mkdir()
        self.made_pkg("deb-x", files, **kw)
        self.assertIn(why, self.q("install", "deb-x", ok=False))
        self.assertNotIn("deb-x", self.installed())

    def test_install_upgrade_remove(self):
        self.made_pkg("deb-lib", {"usr/lib/x86_64-linux-gnu/libx.so.1": F("lib")})
        self.made_pkg("deb-app", depend="deb-lib")
        self.q("sync")
        self.calls.unlink()
        self.q("install", "native", "deb-app")
        self.assertEqual(self.calls.read_text(), "prepare app\nclean\n")
        self.assertEqual(set(self.installed()), {"native", "deb-app", "deb-lib"})
        (self.made / "deb-app-1.0-1.x86_64.qpk").unlink()
        self.made_pkg("deb-app", version="1.1-1", depend="deb-lib")
        self.q("upgrade")
        self.assertEqual(self.calls.read_text(), "prepare app\nclean\nsync\nclean\n")
        self.assertEqual(self.read("usr/bin/deb-app"), "deb-app 1.1-1")
        self.q("--autoremove", "remove", "deb-app")
        self.assertEqual(set(self.installed()), {"native"})
        self.assertFalse((self.root / "usr/lib").exists())
        self.assert_clean()

    def test_times(self):
        """Guile takes a compiled file that is older than its source for an old one, and compiles again at every start."""
        self.made_pkg("deb-a", {f"usr/share/a/{i}": F("x" * 100000) for i in range(40)})
        self.q("sync")
        before = time.time()
        self.q("install", "deb-a")
        times = {(self.root / f"usr/share/a/{i}").stat().st_mtime_ns for i in range(40)}
        self.assertEqual(len(times), 1)
        self.assertLess(abs(times.pop() / 1e9 - before), 60)

    def test_deb_file(self):
        deb = self.t / "app.deb"
        deb.write_text("x")
        self.made_pkg("deb-app")
        self.q("sync")
        self.calls.unlink()
        (self.made / "requested").write_text("deb-app\nnative\n")  # a helper cannot ask for other packages
        self.q("install", deb)
        self.assertEqual(self.calls.read_text(), f"prepare {deb}\nclean\n")
        self.assertEqual(set(self.installed()), {"deb-app"})
        self.assertIn("No such file", self.q("install", self.t / "none.deb", ok=False))
        (self.root / "etc/quarry.d/z.repo").unlink()
        self.assertIn("quarry-debian", self.q("install", deb, ok=False))

    def test_helper_is_asked_only_for_its_own_names(self):
        self.q("sync")
        self.assertEqual(self.calls.read_text(), "sync\n")
        self.q("install", "native")
        self.q("install", "debnative", ok=False)
        self.assertEqual(self.calls.read_text(), "sync\n")

    def test_helper_failure(self):
        self.say("echo no network >&2; exit 1")
        self.assertIn("no network", self.q("install", "deb-app", ok=False))
        self.assertIn("could not be looked up", self.q("sync", ok=False))
        self.assertIn("1 packages", self.out)  # the official repository is refreshed all the same
        self.q("install", "native")

    def test_nothing_asked_for_yet(self):
        self.q("sync")
        self.assertNotIn("warning", self.out)
        self.assertIn("no package named 'deb-app'", self.q("install", "deb-app", ok=False))

    def test_preview_makes_nothing(self):
        self.q("--dry-run", "install", "deb-app", ok=False)
        self.q("--dry-run", "upgrade")
        self.assertFalse(self.calls.exists())

    def test_no_scripts_rights_or_claims(self):
        self.refused(install="post_install() { :; }\n", why="cannot have an install script")
        self.refused({"usr/bin/x": F("x", 0o4755)}, why="mode 4755")
        self.refused({"usr/bin/x": F("x", 0o2755)}, why="mode 2755")
        self.refused({"usr/share/x/y": F("x", 0o666)}, why="mode 0666")
        self.refused({"usr/share/x": D(0o1777)}, why="mode 1777")
        for key in ("provide", "conflict", "replace"):
            self.refused(**{key: "native"}, why="cannot take the place of native")

    def test_closed_places(self):
        for path in ("var/lib/x", "boot/vmlinuz", "root/.profile", "home/x/y", "bin", "etc/passwd", "etc/profile.d/x.sh",
                     "etc/dinit.d/x", "usr/lib/dinit.d/x", "etc/pam.d/x", "etc/doas.conf", "etc/doas.d/x", "usr/share/quarry/keys/x.pub",
                     "usr/lib/quarry/triggers/x", "etc/quarry.d/x.repo", "usr/lib/udev/rules.d/x.rules", "usr/lib/modprobe.d/x.conf",
                     "usr/share/dbus-1/system-services/x.service", "etc/ld.so.conf", "etc/ld-musl-x86_64.path", "usr/lib/libz.so.1",
                     "usr/lib/ld-musl-x86_64.so.1", "etc/ssl/certs/x.pem", "etc/xdg/autostart/x.desktop",
                     "usr/lib/python3.14/site-packages/x.pth", "usr/lib/python314.zip"):
            with self.subTest(path):
                self.refused({path: F("x")})
        self.made_pkg("deb-ok", {"etc/app/app.conf": F("x"), "opt/app/app": F("x", 0o755), "usr/lib/app/libapp.so": F("x"),
                                 "usr/lib/python3/dist-packages/x.zip": F("x"), "usr/lib/python3.13/os.py": F("x"),
                                 "usr/lib/ld-linux-x86-64.so.2": L("x86_64-linux-gnu/ld-linux-x86-64.so.2")}, conffile="/etc/app/app.conf")
        self.q("install", "deb-ok")

    def test_links_lead_to_no_closed_place(self):
        why = "cannot have /etc/dinit.d/x, where the system looks"
        (self.root / "etc/dinit.d").mkdir()
        (self.root / "usr/share/native").symlink_to("/etc/dinit.d")
        (self.root / "usr/share/var").symlink_to("../../var")
        self.refused({"usr/share/native/x": F("x")}, why)
        self.refused({"usr/share/native/new/er/x": F("x")}, "cannot have /etc/dinit.d/new/er/x")
        self.refused({"usr/share/var/x": F("x")}, "cannot have /var/x")
        # the link and the file in two packages, together and one after the other
        self.made_pkg("deb-link", {"usr/share/way": L("../../etc/dinit.d")})
        self.made_pkg("deb-file", {"usr/share/way/x": F("x")}, depend="deb-link")
        self.q("install", "deb-file", ok=False)
        self.assertNotIn("deb-file", self.installed())
        self.q("install", "deb-link")
        self.assertIn(why, self.q("install", "deb-file", ok=False))
        self.assertEqual(list((self.root / "etc/dinit.d").iterdir()), [])
        # links between open places are fine
        (self.root / "usr/share/open").mkdir()
        (self.root / "usr/share/way2").symlink_to("open")
        self.made_pkg("deb-fine", {"usr/share/way2/new/x": F("x")})
        self.q("install", "deb-fine")
        self.assertEqual(self.read("usr/share/open/new/x"), "x")

    def both(self, who):
        """The file that two packages have: whose it is, and whether quarry is content."""
        self.assertEqual(self.read("usr/share/both"), who)
        self.assertIn("0 problems", self.q("verify"))

    def test_native_files_stay(self):
        """The file of Andesite's own package counts, whichever of the two comes first."""
        self.pkg("own", files={"usr/share/both": F("own"), "usr/share/link": L("own")})
        self.index()
        two = {"usr/share/both": F("foreign"), "usr/share/link": L("foreign"), "usr/share/deb": F("x")}
        self.made_pkg("deb-x", two)
        for names in (("own", "deb-x"), ("deb-x", "own")):
            for together in (True, False):
                with self.subTest(names=names, together=together):
                    for args in ([names] if together else [(n,) for n in names]):
                        self.q("install", *args)
                    self.both("own")
                    self.assertEqual(os.readlink(self.root / "usr/share/link"), "own")
                    self.q("--reinstall", "install", "deb-x")
                    self.both("own")
                    self.made_pkg("deb-x", two, version="1.1-1")
                    self.q("upgrade")
                    self.both("own")
                    self.q("remove", "deb-x")
                    self.both("own")
                    self.q("remove", "own")
                    self.assertEqual([p.name for p in (self.root / "usr/share").iterdir()], ["quarry"])
                    (self.made / "deb-x-1.1-1.x86_64.qpk").unlink()
                    self.made_pkg("deb-x", two)
        self.assert_clean()

    def test_native_package_goes_first(self):
        """Its file stays for the package that is left, which gets its own back when it is installed again."""
        self.pkg("own", files={"usr/share/both": F("own")})
        self.index()
        self.made_pkg("deb-x", {"usr/share/both": F("foreign")})
        self.q("install", "own", "deb-x")
        self.q("remove", "own")
        self.assertEqual(self.read("usr/share/both"), "own")
        self.q("--reinstall", "install", "deb-x")
        self.both("foreign")

    def test_interrupted_while_a_file_changes_hands(self):
        self.pkg("own", files={"usr/share/both": F("own"), "usr/share/more": F("more")})
        self.index()
        self.made_pkg("deb-x", {"usr/share/both": F("foreign"), "usr/share/deb": F("x")})
        for first, second in (("deb-x", "own"), ("own", "deb-x")):
            for point in ("journal", "staged", "planned", "renaming", "renamed", "removed", "recorded"):
                with self.subTest(first=first, point=point):
                    self.q("install", first)
                    self.r("install", second, ok=None, env={"QUARRY_CRASH": point})
                    self.q("clean")
                    self.both("own" if "own" in self.installed() else "foreign")
                    self.q("install", second)
                    self.both("own")
                    self.assert_clean()
                    self.q("remove", "own", "deb-x")
                    self.assertEqual([p.name for p in (self.root / "usr/share").iterdir()], ["quarry"])

    def test_native_configuration_stays(self):
        self.pkg("own", files={"etc/own.conf": F("own")}, conffile="/etc/own.conf")
        self.index()
        self.made_pkg("deb-x", {"etc/own.conf": F("foreign")}, conffile="/etc/own.conf")
        self.q("install", "own")
        (self.root / "etc/own.conf").write_text("changed")
        self.q("install", "deb-x")
        self.assertEqual(self.read("etc/own.conf"), "changed")
        self.assertFalse((self.root / "etc/own.conf.new").exists())
        self.q("remove", "deb-x")
        self.assertEqual(self.read("etc/own.conf"), "changed")

    def test_other_conflicts_are_still_refused(self):
        self.pkg("own", files={"usr/share/both": F("own")})
        self.pkg("other", files={"usr/share/both": F("other")})
        self.index()
        self.made_pkg("deb-x", {"usr/share/both": F("foreign")})
        self.made_pkg("deb-y", {"usr/share/both": F("foreign 2")})
        self.assertIn("is in both", self.q("install", "deb-x", "deb-y", ok=False))
        self.assertIn("is in both", self.q("install", "deb-x", "own", "other", ok=False))
        self.q("install", "deb-x", "own")
        self.assertIn("belongs to own", self.q("install", "other", ok=False))
        self.both("own")
        self.q("remove", "own")
        self.assertIn("belongs to deb-x", self.q("install", "deb-y", ok=False))
        self.q("remove", "deb-x")
        (self.root / "usr/share/mine").write_text("the administrator's")
        self.refused({"usr/share/mine": F("x")}, why="belongs to no package")

    def test_names_keep_the_prefix(self):
        self.made_pkg("quarry")
        self.assertIn("is not named deb-", self.q("sync", ok=False))

    def test_configuration(self):
        for kw, why in ((dict(helper=None), "belong together"), (dict(foreign=None), "belong together"), (dict(helper="helper"), "full path"),
                        (dict(url="https://example.org/x"), "a directory"), (dict(foreign="No!"), "needs a name")):
            self.conf(**kw)
            self.assertIn(why, self.q("list", ok=False))

    def test_removed_repository_leaves_working_packages(self):
        self.made_pkg("deb-app")
        self.q("install", "deb-app")
        (self.root / "etc/quarry.d/z.repo").unlink()
        self.q("upgrade")
        self.q("remove", "deb-app")
        self.assertEqual(self.installed(), {})


class Malicious(Base):
    def attack(self, files=None, expect="", **kw):
        outside = self.t / "outside"
        outside.mkdir(exist_ok=True)
        p = make_qpk(self.t / "evil.qpk", "evil", "1-1", files or {"usr/x": F("x")}, **kw)
        out = self.q("install", p, ok=False)
        self.assertIn(expect, out)
        self.assertEqual(list(outside.iterdir()), [])
        self.assertEqual(self.installed(), {})
        self.assertEqual(sorted(p.name for p in self.t.iterdir()), sorted(["root", "repo", "k.sec", "k.pub", "evil.qpk", "outside"]))

    def test_unsafe_paths(self):
        for bad in ("../outside/f", "/etc/f", "usr/../../outside/f", "usr//f", "usr/./f", "..", "usr/\x1b[2Jf"):
            with self.subTest(bad=bad):
                self.attack(tamper=lambda m, f, bad=bad: (m + [tar_member(bad, data=b"x")],
                                                          f + [f"f\t0644\t1\t{sha(b'x')}\t{bad}"]), expect="unsafe path")

    def test_member_not_in_manifest(self):
        self.attack(tamper=lambda m, f: (m + [tar_member("../outside/f", data=b"x")], f), expect="not in the file list")
        self.attack(tamper=lambda m, f: (m + [m[-1]], f), expect="twice")
        self.attack(tamper=lambda m, f: (m[:-1], f), expect="missing")

    def test_content_mismatch(self):
        self.attack(tamper=lambda m, f: (m[:-1] + [tar_member("usr/x", data=b"y")], f), expect="checksum")
        self.attack(tamper=lambda m, f: (m[:-1] + [tar_member("usr/x", data=b"longer")], f), expect="file list")
        self.attack(tamper=lambda m, f: (m[:-1] + [tar_member("usr/x", tarfile.SYMTYPE, link="/etc")], f), expect="wrong type")
        self.attack(tamper=lambda m, f: (m[:-1] + [tar_member("usr/x", tarfile.CHRTYPE)], f), expect="wrong type")

    def test_file_through_own_symlink(self):
        self.attack(tamper=lambda m, f: (m + [tar_member("usr/l", tarfile.SYMTYPE, link=str(self.t / "outside")),
                                              tar_member("usr/l/f", data=b"x")],
                                         f + [f"l\t0777\t0\t-\tusr/l\t{self.t}/outside", f"f\t0644\t1\t{sha(b'x')}\tusr/l/f"]),
                    expect="not a directory")

    def test_symlink_from_another_package_cannot_escape(self):
        outside = self.t / "outside"
        outside.mkdir()
        for target in (str(outside), "../../../../../../.." + str(outside)):
            a = make_qpk(self.t / "a.qpk", "a", "1-1", {"usr/l": L(target)})
            b = make_qpk(self.t / "b.qpk", "b", "1-1", {"usr/l/f": F("x")})
            self.q("install", a)
            self.q("install", b, ok=None)
            self.assertEqual(list(outside.iterdir()), [])
            self.q("remove", "--cascade", *self.installed())

    def test_hardlink_outside(self):
        for link in ("../outside/f", "/etc/passwd", "usr/later"):
            self.attack(tamper=lambda m, f, link=link: (m + [tar_member("usr/h", tarfile.LNKTYPE, link=link)],
                                                        f + [f"f\t0644\t1\t{sha(b'x')}\tusr/h"]), expect="bad hard link")

    def test_staging_names_do_not_collide(self):
        p = make_qpk(self.t / "pkg.qpk", "pkg", "1-1",
                     {"usr/bin/.quarry~3": F("hidden"), "usr/bin/a": F("a")})
        self.q("install", p)
        self.assertEqual((self.read("usr/bin/.quarry~3"), self.read("usr/bin/a")), ("hidden", "a"))
        self.q("verify")
        (self.root / "usr/bin").mkdir(parents=True, exist_ok=True)
        (self.root / "usr/bin/.quarry~2").write_text("keep")
        self.pkg("a", files={"usr/bin/c": F("c"), "usr/bin/d": F("d")})
        self.install("a")
        self.assertEqual((self.read("usr/bin/.quarry~2"), self.read("usr/bin/c"), self.read("usr/bin/d")),
                         ("keep", "c", "d"))
        self.q("verify")
        self.assertEqual([p for p in self.root.rglob("*") if p.name.startswith(".quarry-")], [])

    def test_bad_metadata(self):
        self.attack(info="name = ../evil\nversion = 1-1\n", expect="package name")
        self.attack(info="name = evil\nversion = 1/2\n", expect="version")
        self.attack(info="name = evil\n", expect="version")
        self.attack(info="name = evil\nversion = 1-1\nsize = -4\n", expect="bad number")
        self.attack(info="name = evil\nversion = 1-1\ndepend = a b;c\n", expect="bad dependency")
        self.attack(info="name = evil\nversion = 1-1\nconffile = /etc/passwd\n", expect="conffile")
        for line in ("f\t0644", "x\t0644\t0\t-\tusr/q", "f\t99999\t0\t-\tusr/q", f"f\t0644\t0\tabc\tusr/q", "l\t0777\t0\t-\tusr/q", "junk"):
            self.attack(tamper=lambda m, f, line=line: (m, f + [line]))

    def test_damaged_archives(self):
        good = self.pkg("a").read_bytes()
        raw = subprocess.run(["zstd", "-dqc"], input=good, stdout=subprocess.PIPE, check=True).stdout
        cases = [b"", b"junk" * 200, good[:-5], good[:len(good) // 2], raw]
        for cut in (100, 512, 700, 1024, 2000):
            cases.append(subprocess.run(["zstd", "-qc"], input=raw[:cut], stdout=subprocess.PIPE).stdout)
        for i in range(0, 2600, 37):  # flip bytes all over the tar stream
            b = bytearray(raw)
            b[i] ^= 0xFF
            cases.append(subprocess.run(["zstd", "-qc"], input=bytes(b), stdout=subprocess.PIPE).stdout)
        for i, c in enumerate(cases):
            with self.subTest(case=i):
                (self.t / "d.qpk").write_bytes(c)
                self.q("install", self.t / "d.qpk", ok=False if i < 10 else None)
                if i < 10:
                    self.assertEqual(self.installed(), {})
                self.q("remove", *self.installed()) if self.installed() else None


class Interruptions(Base):
    POINTS = ["journal", "staged", "planned", "renaming", "renamed", "removed", "recorded", "script"]

    def test_every_point(self):
        def files(v):
            return {**{f"usr/share/a/{i}": F(f"{v}{i}") for i in range(6)}, f"usr/share/a/only{v}": F("x"),
                    "usr/bin/h1": F(v, 0o755), "usr/bin/h2": H("usr/bin/h1"), "etc/a.conf": F(v)}
        for upgrade in (False, True):
            for point in self.POINTS:
                with self.subTest(point=point, upgrade=upgrade):
                    shutil.rmtree(self.root)
                    self.root.mkdir()
                    if upgrade:
                        self.pkg("a", "1-1", files=files("1"), conffile="/etc/a.conf", install="post_upgrade() { :; }")
                        self.install("a")
                        (self.root / "etc/a.conf").write_text("mine")
                    self.pkg("a", "2-1", files=files("2"), conffile="/etc/a.conf", install="post_upgrade() { :; }; post_install() { :; }")
                    self.index()
                    cmd = ["upgrade"] if upgrade else ["install", "a"]
                    r = self.r(*cmd, ok=None, env={"QUARRY_CRASH": point})
                    if point == "script" and "configuring" not in r:
                        continue
                    self.q("clean")  # any changing command repairs first
                    have = self.installed().get("a")
                    self.assertEqual(have, "2-1" if point not in ("journal", "staged") else "1-1" if upgrade else None)
                    if have:
                        self.assert_clean()
                        self.assertEqual(self.read("usr/share/a/3"), have[0] + "3")
                        self.assertEqual((self.root / f"usr/share/a/only{3 - int(have[0])}").exists(), False)
                        if upgrade:
                            self.assertEqual(self.read("etc/a.conf"), "mine")
                            self.assertEqual((self.root / "etc/a.conf.new").exists(), have == "2-1")
                    self.r(*cmd)
                    self.assertEqual(self.installed(), {"a": "2-1"})
                    self.assert_clean()

    def test_stage_record_precedes_journal_info(self):
        # Manifest order is usr, usr/bin, usr/bin/a. A legacy name beside a
        # destination is user data, not a temporary of the new transaction.
        p = make_qpk(self.t / "a.qpk", "a", "1-1", {"usr/bin/a": F("a")})
        (self.root / "usr/bin").mkdir(parents=True)
        legacy = self.root / "usr/bin/.quarry~2"
        legacy.write_text("keep")
        self.q("install", p, ok=False, env={"QUARRY_CRASH": "journal-info"})
        journal = self.root / "var/lib/quarry/journal"
        self.assertTrue((journal / "info").is_file())
        self.q("clean")
        self.assertTrue(legacy.is_file())
        self.assertEqual(legacy.read_text(), "keep")
        self.assertFalse(journal.exists())
        self.assertEqual(self.installed(), {})
        self.assertFalse((self.root / "usr/bin/a").exists())

    def test_legacy_stage_recovery(self):
        p = make_qpk(self.t / "a.qpk", "a", "1-1", {"usr/bin/a": F("a")})
        self.q("install", p, ok=False, env={"QUARRY_CRASH": "staged"})
        marker = self.root / "var/lib/quarry/journal/stage"
        prefix = marker.read_text()
        self.assertRegex(prefix, r"^\.quarry-[0-9a-f]{16}~$")
        legacy = self.root / "usr/bin/.quarry~2"
        (self.root / f"usr/bin/{prefix}2").rename(legacy)
        marker.unlink()  # Old Quarry journal layout and staging name.
        self.q("clean")
        self.assertFalse(legacy.exists())
        self.assertEqual(self.installed(), {})
        self.assert_clean()

    def test_incomplete_stage_record_is_rejected(self):
        p = make_qpk(self.t / "a.qpk", "a", "1-1", {"usr/bin/a": F("a")})
        self.q("install", p, ok=False, env={"QUARRY_CRASH": "staged"})
        journal = self.root / "var/lib/quarry/journal"
        marker = journal / "stage"
        prefix = marker.read_text()
        for broken in (prefix[:-1].encode(), prefix.encode() + b"\x00junk"):
            with self.subTest(record=broken):
                marker.write_bytes(broken)
                self.assertIn("bad staging prefix", self.q("clean", ok=False))
                self.assertTrue(journal.exists())
                self.assertEqual(self.read(f"usr/bin/{prefix}2"), "a")
        marker.write_text(prefix)
        self.q("clean")
        self.assert_clean()

    def test_interrupted_staging_removes_new_directories_and_restores_modes(self):
        data = self.root / "opt/data"
        data.mkdir(parents=True)
        data.chmod(0o755)
        self.pkg("a", files={"opt/data": D(0o700), "opt/data/f": F("x"), "new/dir/f": F("x")})
        self.index()
        self.r("install", "a", ok=None, env={"QUARRY_CRASH": "staged"})
        self.q("clean")
        self.assertFalse((self.root / "new").exists())
        self.assertEqual(stat.S_IMODE(data.stat().st_mode), 0o755)
        self.assertFalse((data / "f").exists())
        self.assertEqual(self.installed(), {})
        self.assert_clean()

    def test_replaced_package_goes_after_a_crash(self):
        self.pkg("old", files={"usr/bin/x": F("1"), "usr/lib/old": F("1")})
        self.pkg("m")
        self.install("old", "m")
        self.pkg("new", files={"usr/bin/x": F("2")}, replace="old")
        self.pkg("m", "2-1")
        for point in ("staged", "recorded", "removing"):  # m comes first, then new; then old is removed
            with self.subTest(point=point):
                self.pkg("m", f"{len(point)}-1")
                self.index()
                self.r("upgrade", ok=None, env={"QUARRY_CRASH": point})
                self.r("upgrade")
                self.assertEqual(sorted(self.installed()), ["m", "new"])
                self.assertFalse((self.root / "usr/lib/old").exists())
                self.assertEqual(self.read("usr/bin/x"), "2")
                self.assertFalse((self.root / "var/lib/quarry/removing").exists())
                self.assert_clean()
                self.pkg("old", "1.1-1", files={"usr/lib/old": F("1")})
                self.index()
                self.q("remove", "new")
                self.r("install", "old")

    def test_failure_while_unpacking_leaves_nothing(self):
        def damage(members, manifest):
            members[-1] = tar_member("usr/lib/z", data=b"wrong")
        self.pkg("a")
        self.pkg("b", files={"usr/lib/y": F("fine"), "usr/lib/z": F("right")}, tamper=damage)
        self.assertIn("checksum of usr/lib/z", self.install("a", "b", ok=False))
        self.assertEqual(self.installed(), {"a": "1.0-1"})
        self.assertFalse((self.root / "usr/lib").exists())
        self.assert_clean()

    def test_output_reader_gone(self):
        # "quarry upgrade | head", or a daemon that restarts: the operation goes on.
        for n in "abc":
            self.pkg(n)
        self.index()
        p = subprocess.Popen([QUARRY, "--root", self.root, "-y", "--no-sync", "--repo", self.repo, "--key", self.t / "k.pub", "install", "a", "b", "c"],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
        while b"(1/3)" not in p.stdout.readline():
            pass
        p.stdout.close()
        p.wait()
        self.assertEqual(sorted(self.installed()), ["a", "b", "c"])
        self.assert_clean()

    def test_recovery_does_not_undo_the_version_before(self):
        # Its record, which has just been replaced, says which directories were new when it was installed.
        private = self.root / "var/lib/private"
        private.mkdir(parents=True)
        for v in ("1-1", "2-1"):
            self.pkg("a", v, files={"var/lib/private": D(0o700), "srv/empty": D(), "usr/bin/a": F(v)})
            self.index()
            self.r("install", "a", ok=None, env={"QUARRY_CRASH": "recorded"} if v == "2-1" else {})
        self.q("clean")
        self.assertEqual(self.installed(), {"a": "2-1"})
        self.assertTrue((self.root / "srv/empty").is_dir())
        self.assertEqual(stat.S_IMODE(private.stat().st_mode), 0o700)
        self.assertEqual(sorted(p.name for p in (self.root / "var/lib/quarry/installed/a").iterdir()), ["files", "info"])
        self.assert_clean()

    def test_moved_conffile_is_kept_after_a_crash(self):
        # Its new package does not mark it as configuration, and its old one no longer has it.
        self.pkg("a", "1-1", files={"etc/x": F("one"), "usr/bin/a": F("")}, conffile="/etc/x")
        self.pkg("b", "1-1")
        self.install("a", "b")
        (self.root / "etc/x").write_text("mine")
        self.pkg("a", "2-1")
        self.pkg("b", "2-1", files={"etc/x": F("two")})
        self.index()
        self.r("upgrade", ok=None, env={"QUARRY_CRASH": "recorded"})
        self.r("upgrade")
        self.assertEqual((self.read("etc/x"), self.read("etc/x.saved")), ("two", "mine"))
        self.assertFalse((self.root / "var/lib/quarry/moving").exists())

    def test_interrupted_removal(self):
        self.pkg("a")
        self.install("a")
        self.q("remove", "a", ok=False, env={"QUARRY_CRASH": "removing"})
        self.assertEqual(self.installed(), {"a": "1.0-1"})
        self.q("remove", "a")
        self.assertEqual(self.installed(), {})
        self.pkg("b")
        self.install("a", "b")
        self.q("remove", "a", "b", ok=False, env={"QUARRY_CRASH": "removing"})
        self.assertEqual(len(self.installed()), 2)
        self.q("clean")  # half of it is gone: the rest follows
        self.assertEqual(self.installed(), {})

    def test_concurrent_runs_wait(self):
        for n in "abcdef":
            self.pkg(n)
        self.index()
        ps = [subprocess.Popen([QUARRY, "--root", self.root, "-y", "--repo", self.repo, "--key", self.t / "k.pub", "install", n],
                               stdout=subprocess.DEVNULL, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0")) for n in "abcdef"]
        self.assertEqual([p.wait() for p in ps], [0] * 6)
        self.assertEqual(sorted(self.installed()), list("abcdef"))
        self.assert_clean()


class PowerLoss(Base):
    """Like Interruptions, but what was not synced is lost too, as far as a file system may lose it: the
    file is there, because names and modes go through the journal in order, and it is empty."""
    SHIM = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
static struct { dev_t dev; ino_t ino; int fd; } unsynced[4096];
static int n;
static void synced(dev_t dev, ino_t ino)
{
	for (int i = 0; i < n; i++)
		if (unsynced[i].fd >= 0 && unsynced[i].dev == dev && (!ino || unsynced[i].ino == ino)) {
			close(unsynced[i].fd);
			unsynced[i].fd = -1;
		}
}
ssize_t write(int fd, const void *b, size_t len)
{
	struct stat st;
	char path[64];
	if (fd > 2 && !fstat(fd, &st) && S_ISREG(st.st_mode) && n < 4096) {
		synced(st.st_dev, st.st_ino);
		snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
		unsynced[n].dev = st.st_dev;
		unsynced[n].ino = st.st_ino;
		unsynced[n++].fd = open(path, O_WRONLY | O_CLOEXEC);
	}
	return ((ssize_t (*)(int, const void *, size_t))dlsym(RTLD_NEXT, "write"))(fd, b, len);
}
int fsync(int fd)
{
	struct stat st;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode))
		synced(st.st_dev, st.st_ino);
	return 0;
}
int syncfs(int fd)
{
	struct stat st;
	if (!fstat(fd, &st))
		synced(st.st_dev, 0);
	return 0;
}
void _exit(int code)
{
	for (int i = 0; code == 99 && i < n; i++)
		if (unsynced[i].fd >= 0 && ftruncate(unsynced[i].fd, 0))
			perror("ftruncate");
	for (;;)
		syscall(SYS_exit_group, code);
}
"""

    def setUp(self):
        super().setUp()
        (self.t / "shim.c").write_text(self.SHIM)
        subprocess.run(["cc", "-shared", "-fPIC", "-o", self.t / "shim.so", self.t / "shim.c", "-ldl"], check=True)
        self.env = dict(os.environ, LD_PRELOAD=str(self.t / "shim.so"), NO_COLOR="1",
                        ASAN_OPTIONS="detect_leaks=0:verify_asan_link_order=0")

    def files(self, v):
        return {**{f"usr/share/a/{v}/{i}": F(f"{v}{i}") for i in range(10)}, "usr/bin/a": F(v, 0o755), "usr/bin/b": L("a"), "etc/a.conf": F(v)}

    def check(self, point, upgrade, run):
        self.pkg("a", "1-1", files=self.files("1"), conffile="/etc/a.conf")
        self.index()
        if upgrade:
            run(self.repo_args("install", "a"), 0)
        self.pkg("a", "2-1", files=self.files("2"), conffile="/etc/a.conf")
        self.index()
        tree = ["find", self.root, "-path", self.root / "var", "-prune", "-o", "-printf", "%P %M %l\\n"]
        before = run(tree, 0)
        run(self.repo_args(*(["upgrade"] if upgrade else ["install", "a"])), 99, dict(self.env, QUARRY_CRASH=point))
        run([QUARRY, "--root", self.root, "clean"], 0)
        have = run([QUARRY, "--root", self.root, "list"], 0).strip()
        self.assertEqual(have, "a 2-1" if point not in ("journal-info", "journal", "staged") else "a 1-1" if upgrade else "")
        self.assertIn("0 problems", run([QUARRY, "--root", self.root, "verify"], 0))
        if have != "a 2-1":
            self.assertEqual(sorted(run(tree, 0).split("\n")), sorted(before.split("\n")))
        if have:
            self.assertIn("/usr/bin/a\n", run([QUARRY, "--root", self.root, "files", "a"], 0))
        left = run(["find", self.root, "-name", ".quarry*", "-o", "-name", "journal", "-o", "-name", "*.tmp~"], 0)
        self.assertEqual(left, "")

    def repo_args(self, *args):
        return [QUARRY, "--root", self.root, "--yes", "--repo", self.repo, "--key", self.t / "k.pub", *args]

    def run_here(self, cmd, code, env=None):
        r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, env=env or self.env)
        self.assertEqual(r.returncode, code, r.stdout + r.stderr)
        return r.stdout

    def test_every_point(self):
        for upgrade in (False, True):
            for point in ("journal-info", "journal", "staged", "planned", "renaming", "renamed", "removed", "recorded"):
                with self.subTest(point=point, upgrade=upgrade):
                    shutil.rmtree(self.root)
                    self.root.mkdir()
                    self.check(point, upgrade, self.run_here)

    @unittest.skipUnless(os.geteuid() == 0, "needs root")
    def test_separate_file_systems(self):
        # /usr and /var mounted for one shell and its children only; it reads commands from here.
        (self.root / "usr").mkdir()
        (self.root / "var").mkdir()
        script = 'mount -t tmpfs none "$0/usr" && mount -t tmpfs none "$0/var" && echo ready || exit 1\n' \
                 'while read -r cmd; do eval "$cmd"; rc=$?; echo; echo "status $rc"; done'
        for point in ("staged", "planned", "recorded"):
            with self.subTest(point=point):
                sh = subprocess.Popen(["unshare", "-m", "sh", "-c", script, self.root], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.DEVNULL, text=True)
                self.addCleanup(sh.communicate)
                if sh.stdout.readline() != "ready\n":
                    self.skipTest("cannot mount here")

                def run(cmd, code, env=None):
                    env = env or self.env
                    line = ["env", *(f"{k}={env[k]}" for k in ("LD_PRELOAD", "ASAN_OPTIONS", "QUARRY_CRASH") if k in env), *cmd]
                    sh.stdin.write(shlex.join(map(str, line)) + "\n")
                    sh.stdin.flush()
                    out = ""
                    while not (x := sh.stdout.readline()).startswith("status "):
                        self.assertTrue(x, out)
                        out += x
                    self.assertEqual(x, f"status {code}\n", out)
                    return out[:-1]
                self.check(point, False, run)
                sh.communicate()


@unittest.skipUnless(os.geteuid() == 0, "needs root")
class Scripts(Base):
    def setUp(self):
        super().setUp()
        busybox = shutil.which("busybox")
        files = {"usr/bin/sh": F(Path(busybox).read_bytes(), 0o755), "bin": L("usr/bin"), "proc": D(), "dev": D()} if busybox else None
        if not busybox or b"statically linked" not in subprocess.run(["file", busybox], capture_output=True).stdout:
            self.skipTest("needs a static busybox on the host")
        self.pkg("sh", files=files)
        self.log = self.root / "log"

    def script(self, tag):
        return "".join(f'{f}() {{ echo "{tag} {f} $1" >>/log; }}\n'
                       for f in ("post_install", "post_upgrade", "pre_remove", "post_remove"))

    def test_order_and_arguments(self):
        # a is first in the order, yet its script can rely on sh from the same transaction
        self.pkg("a", "1-1", install=self.script("a1"))
        self.install("a", "sh")
        self.pkg("a", "2-1", install=self.script("a2") + '[ -e /proc/self ] && [ -c /dev/null ] && echo mounted >>/log\n')
        self.index()
        self.r("upgrade")
        self.q("remove", "a")
        self.assertEqual([x for x in self.log.read_text().splitlines() if x != "mounted"],
                         ["a1 post_install ", "a2 post_upgrade 1-1", "a2 pre_remove 2-1", "a2 post_remove 2-1"])
        self.assertIn("mounted", self.log.read_text())
        self.assertEqual(subprocess.run(["findmnt", "-R", self.root / "proc"], stdout=subprocess.DEVNULL).returncode, 1)

    def test_script_queue_compares_complete_lines(self):
        # The dependency is queued first, and its line ends with the dependent's line.
        self.pkg("ba", install=self.script("ba"))
        self.pkg("a", depend="ba", install=self.script("a"))
        self.install("a", "sh")
        self.assertEqual(self.log.read_text().splitlines(), ["ba post_install ", "a post_install "])

    def test_failure_and_no_scripts(self):
        self.pkg("a", install="post_install() { exit 3; }")
        self.assertIn("status 3", self.install("a", "sh"))
        self.assertIn("a", self.installed())
        self.pkg("b", install=self.script("b"))
        self.index()
        self.r("--no-scripts", "install", "b")
        self.assertFalse(self.log.exists())

    def test_triggers(self):
        def runs():
            t = self.log.read_text().split() if self.log.exists() else []
            self.log.write_text("")
            return t
        logger = {"usr/bin/note": F('#!/bin/sh\necho "$@" >>/log\n', 0o755)}
        T = "usr/lib/quarry/triggers/"
        self.pkg("mime", files={**logger, T + "mime": F("# c\npath = usr/share/mime/packages/\npath = /usr/share/more/\nrun = /usr/bin/note mime\n"),
                                T + "icons": F("path = usr/share/icons/\nrun = /usr/bin/note icons\n")})
        self.install("mime", "sh")
        self.assertEqual(runs(), ["icons", "mime"])           # new triggers run
        self.pkg("a", files={"usr/share/mime/packages/a.xml": F("1"), "usr/share/mime/packages/b.xml": F("1"), "usr/share/iconsnot/x": F("1")},
                 install='post_install() { echo script >>/log; }')
        self.install("a")
        self.assertEqual(runs(), ["script", "mime"])          # once, after the scripts
        self.pkg("a", "2-1", files={"usr/share/mime/packages/a.xml": F("1"), "usr/share/mime/packages/b.xml": F("1"), "usr/share/doc/a": F("2")})
        self.index()
        self.r("upgrade")
        self.assertEqual(runs(), [])                           # nothing changed there
        self.pkg("a", "3-1", files={"usr/share/more/deep/a": F("1")})
        self.index()
        self.r("upgrade", ok=None, env={"QUARRY_CRASH": "recorded"})
        self.assertEqual(runs(), [])
        self.q("clean")                                        # caught up after the crash
        self.assertEqual(runs(), ["mime"])
        self.q("remove", "a")
        self.assertEqual(runs(), ["mime"])
        self.pkg("bad", files={T + "bad": F("path = usr/\nrun = note x\n"), T + "gone": F("path = usr/\nrun = /usr/bin/gone\n"),
                               T + "fails": F("path = usr/\nrun = /bin/sh -c false\n")})
        out = self.install("bad")
        for text in ("full path", "there is no /usr/bin/gone", "fails: trigger failed (status 1)"):
            self.assertIn(text, out)
        self.assertFalse((self.root / "var/lib/quarry/changed").exists())

    def test_script_interrupted_with_quarry(self):
        # Ctrl+C reaches the whole process group, a shutdown every process.
        self.pkg("a", install='post_install() { [ -e /go ] || { echo started; sleep 60; }; echo a >>/log; }')
        self.pkg("b", install=self.script("b"))
        self.index()
        p = subprocess.Popen([QUARRY, "--root", self.root, "-y", "--no-sync", "--repo", self.repo, "--key", self.t / "k.pub", "install", "a", "b", "sh"],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"),
                             start_new_session=True)
        while (line := p.stdout.readline()) and b"started" not in line:
            pass
        os.killpg(p.pid, signal.SIGTERM)
        p.communicate()
        self.assertNotEqual(p.returncode, 0)
        self.assertFalse(self.log.exists())
        (self.root / "go").touch()
        self.q("clean")
        self.assertEqual(self.log.read_text().splitlines(), ["a", "b post_install "])

    def test_script_survives_crash(self):
        self.pkg("a", install=self.script("a"))
        self.install("a", "sh", ok=None, env={"QUARRY_CRASH": "script"})
        self.log.unlink()
        self.q("clean")
        self.assertEqual(self.log.read_text().split()[:2], ["a", "post_install"])


class Http(Base):
    def setUp(self):
        super().setUp()
        repo = self.repo
        self.hits = hits = []

        class Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *a, **k):
                super().__init__(*a, directory=str(repo), **k)

            def log_message(self, *a):
                hits.append(self.path)
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.url = f"http://127.0.0.1:{self.server.server_port}"

    def h(self, *args, **kw):
        return self.q("--repo", self.url, "--key", self.t / "k.pub", *args, **kw)

    def configure_repo(self):
        conf = self.root / "etc/quarry.d"
        conf.mkdir(parents=True)
        (conf / "main.repo").write_text(f"url = {self.url}\n")

    def test_no_refresh_never_fetches_a_missing_index(self):
        self.pkg("app")
        self.install("app")
        self.pkg("app", "2.0-1")
        self.index()
        self.configure_repo()
        for flags in (["--dry-run"], []):
            with self.subTest(flags=flags):
                out = self.q("--key", self.t / "k.pub", "--no-refresh", *flags, "upgrade", ok=False)
                self.assertIn("quarry sync", out)
        self.assertEqual(self.hits, [])
        self.assertEqual(self.installed(), {"app": "1.0-1"})
        self.assertFalse((self.root / "var/lib/quarry/repos/main.db").exists())

    def test_no_refresh_cannot_use_a_one_off_repository(self):
        self.index()
        self.assertIn("--no-refresh", self.h("--no-refresh", "upgrade", ok=False))
        self.assertEqual(self.hits, [])

    def test_no_refresh_accepts_a_cached_empty_repository(self):
        self.index()
        self.configure_repo()
        self.q("--key", self.t / "k.pub", "sync")
        self.hits.clear()
        self.assertIn("nothing to do", self.q("--no-refresh", "upgrade"))
        self.assertEqual(self.hits, [])

    def test_no_refresh_uses_the_version_already_shown(self):
        self.pkg("app")
        self.install("app")
        self.configure_repo()
        archive = self.pkg("app", "2.0-1")
        data = archive.read_bytes()
        self.index()
        self.q("--key", self.t / "k.pub", "sync")
        self.hits.clear()
        self.pkg("app", "3.0-1")
        self.index()
        archive.write_bytes(data)  # The mirror still serves the previously indexed package.
        self.assertIn("1.0-1 -> 2.0-1", self.q("--no-refresh", "upgrade"))
        self.assertEqual(self.hits, ["/app-2.0-1.x86_64.qpk"])
        self.assertEqual(self.installed(), {"app": "2.0-1"})

    def test_preview_fetches_only_the_index(self):
        self.pkg("a")
        self.index()
        self.assertIn("Install (1)", self.h("--dry-run", "install", "a"))
        self.assertEqual(self.hits, ["/andesite.db", "/andesite.db.sig"])
        self.assertEqual(list(self.root.iterdir()), [])

    def test_network_installer_checks_resolution_before_installing(self):
        self.pkg("base")
        self.index()
        (self.t / "profiles").mkdir()
        (self.t / "profiles/minimal").write_text("base\n")
        script = r"""
. "$ANDESITE_INSTALL_LIB/andesite-install"
LIB=$TEST_ROOT REPO=$TEST_URL PROFILE=minimal PACKAGES=$TEST_EXTRA check=$TEST_CHECK
quarry() { "$QUARRY" --key "$TEST_ROOT/k.pub" "$@"; }
prepare_packages
"""
        def prepare(check="", extra=""):
            env = dict(os.environ, ANDESITE_INSTALL_LIB=str(TOP / "src/installer"), TEST_ROOT=str(self.t),
                       TEST_URL=self.url, TEST_CHECK=check, TEST_EXTRA=extra, QUARRY=QUARRY,
                       ASAN_OPTIONS="detect_leaks=0:exitcode=77", UBSAN_OPTIONS="halt_on_error=1:exitcode=77")
            return subprocess.run(["bash", "-c", script], capture_output=True, text=True, env=env, timeout=30)

        self.assertEqual(prepare(check="1").returncode, 0)
        self.assertEqual(self.hits, [])
        self.assertEqual(prepare().returncode, 0)
        self.assertEqual(self.hits, ["/andesite.db", "/andesite.db.sig"])
        failed = prepare(extra="missing")
        self.assertEqual(failed.returncode, 1, failed.stderr)
        self.assertIn("missing", failed.stderr)
        self.assertEqual(self.hits, ["/andesite.db", "/andesite.db.sig"] * 2)

    def test_download_and_cache(self):
        self.pkg("a++", files={"usr/bin/a": F("x")})
        self.index()
        self.h("--download-only", "install", "a++")
        self.assertEqual(self.installed(), {})
        self.h("install", "a++")
        self.assertEqual(sum("qpk" in x for x in self.hits), 1)
        self.assertIn("removed 1 cached", self.q("clean"))
        self.assert_clean()

    def test_tampered_mirror(self):
        p = self.pkg("a")
        self.index()
        p.write_bytes(b"evil" + p.read_bytes()[4:])
        self.assertIn("does not match the signed index", self.h("install", "a", ok=False))
        self.assertEqual(self.installed(), {})
        p.unlink()
        self.assertIn("cannot download", self.h("install", "a", ok=False))
        self.assertEqual(list((self.root / "var/cache/quarry").iterdir()), [])


if __name__ == "__main__":
    unittest.main()
