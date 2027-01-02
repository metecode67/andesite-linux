#!/usr/bin/env python3
"""Exercise tools/mksources with small local recipes and source archives."""
import errno
import fcntl
import hashlib
import io
import os
import queue
import runpy
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class MkSources(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-mksources.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.packages = self.root / "packages"
        self.sources = self.root / "build/sources"
        self.out = self.root / "release"
        self.sources.mkdir(parents=True)
        self.packages.mkdir()
        self.env = dict(os.environ, ANDESITE_PACKAGES=str(self.packages), ANDESITE_BUILD=str(self.root / "build"))

    def recipe(self, name, source, digest):
        d = self.packages / name
        d.mkdir()
        (d / "recipe.sh").write_text(
            f'name={name}\nversion=1.0\nrelease=1\nsummary=test\n'
            f'url=https://example.invalid/\nlicense=MIT\n'
            f'sources=("{source}")\nsha256=("{digest}")\n')

    def source(self, filename, data):
        (self.sources / filename).write_bytes(data)
        return hashlib.sha256(data).hexdigest()

    def run_tool(self, *args, env=None, status=0):
        r = subprocess.run(
            [sys.executable, "-B", str(TOP / "tools/mksources"), *map(str, args)],
            env=env or self.env, cwd=TOP, text=True, capture_output=True, timeout=30)
        self.assertEqual(r.returncode, status, r.stdout + r.stderr)
        return r.stdout + r.stderr

    def test_packs_sources_with_their_file_digests_and_removes_stale_parts(self):
        alpha = self.source("alpha.tar.zst", b"alpha archive\n")
        self.recipe("alpha", "https://example.invalid/alpha.tar.zst", alpha)

        content = io.BytesIO()
        with tarfile.open(fileobj=content, mode="w:gz") as t:
            for name, data in (("project/README", b"hello\n"), ("project/src", b"code\n")):
                info = tarfile.TarInfo(name)
                info.size = len(data)
                info.mode = 0o644
                t.addfile(info, io.BytesIO(data))
        packed = content.getvalue()
        beta_file = self.sources / "beta.tar.gz"
        beta_file.write_bytes(packed)
        beta = "content:" + andesite.content_hash(beta_file)
        self.recipe("beta", "https://gitlab.example/-/archive/main/beta.tar.gz", beta)

        self.out.mkdir()
        (self.out / "andesite-1.0-sources-2.tar").write_bytes(b"stale part")
        (self.out / "keep-me.tar").write_bytes(b"unrelated")

        self.run_tool(self.out)

        self.assertFalse((self.out / "andesite-1.0-sources-2.tar").exists())
        self.assertEqual((self.out / "keep-me.tar").read_bytes(), b"unrelated")
        archives = sorted(p.name for p in self.out.glob("andesite-1.0-sources-*.tar"))
        self.assertEqual(archives, ["andesite-1.0-sources-1.tar"])
        with tarfile.open(self.out / "andesite-1.0-sources-1.tar") as t:
            members = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        self.assertEqual(members, {"sources/alpha.tar.zst": b"alpha archive\n", "sources/beta.tar.gz": packed})
        listing = (self.out / "andesite-1.0-sources.txt").read_text()
        # The list carries the SHA-256 of the file itself, including for a content pin.
        self.assertIn(f"{alpha}  alpha.tar.zst  alpha 1.0\n", listing)
        self.assertIn(f"{hashlib.sha256(packed).hexdigest()}  beta.tar.gz  beta 1.0\n", listing)
        self.assertNotIn("content:", listing)

    def test_packs_bytes_from_a_linked_source_cache_entry(self):
        # A maintainer reuses a verified distfile from a separate cache. The
        # release must remain usable without that cache or its directory layout.
        blob = self.root / "distfiles" / "shared.tar.gz"
        blob.parent.mkdir()
        with tarfile.open(blob, "w:gz") as upstream:
            info = tarfile.TarInfo("alpha/README")
            content = b"fixture source\n"
            info.size = len(content)
            upstream.addfile(info, io.BytesIO(content))
        data = blob.read_bytes()
        (self.sources / "alpha.tar.gz").symlink_to(blob)
        digest = hashlib.sha256(data).hexdigest()
        self.recipe("alpha", "https://example.invalid/alpha.tar.gz", digest)

        self.run_tool(self.out)
        blob.unlink()
        with tarfile.open(self.out / "andesite-1.0-sources-1.tar") as t:
            member = t.getmember("sources/alpha.tar.gz")
            self.assertTrue(member.isfile(), "release contains a cache link instead of the archive")
            self.assertEqual(t.extractfile(member).read(), data)
        listing = (self.out / "andesite-1.0-sources.txt").read_text()
        self.assertIn(f"{digest}  alpha.tar.gz  alpha 1.0\n", listing)

    def test_shared_source_and_hard_link_keep_each_recipe_in_the_listing(self):
        data = b"shared upstream archive\n"
        digest = self.source("alpha.tar", data)
        os.link(self.sources / "alpha.tar", self.sources / "copy.tar")
        for pkg, filename in (("alpha", "alpha.tar"), ("beta", "alpha.tar"), ("gamma", "copy.tar")):
            self.recipe(pkg, "https://example.invalid/" + filename, digest)
        self.run_tool(self.out)
        with tarfile.open(self.out / "andesite-1.0-sources-1.tar") as t:
            self.assertEqual(t.getnames(), ["sources/alpha.tar", "sources/copy.tar"])
            self.assertTrue(t.getmember("sources/copy.tar").islnk())
            self.assertEqual(t.extractfile("sources/copy.tar").read(), data)
        rows = (self.out / "andesite-1.0-sources.txt").read_text().splitlines()
        self.assertEqual(rows[-3:], [f"{digest}  alpha.tar  alpha 1.0", f"{digest}  alpha.tar  beta 1.0",
                                     f"{digest}  copy.tar  gamma 1.0"])

    def test_failed_publish_restores_previous_parts_and_listing(self):
        # Three small sources exceed a lowered part limit, producing three
        # parts. The old release has two parts and a listing; a failure while
        # publishing any part or the listing must leave all of them untouched.
        found = []
        for index in range(3):
            name = f"part{index}.tar"
            digest = self.source(name, bytes([65 + index]) * 1500)
            found.append((SimpleNamespace(name=f"pkg{index}", version="1.0"),
                          [(self.sources / name, digest)]))
        old_files = {
            "andesite-1.0-sources-1.tar": b"old complete part one\n",
            "andesite-1.0-sources-2.tar": b"old complete part two\n",
            "andesite-1.0-sources.txt": b"old complete listing\n",
            "keep-me.tar": b"unrelated\n",
        }
        self.out.mkdir()
        for name, data in old_files.items():
            (self.out / name).write_bytes(data)

        module = runpy.run_path(str(TOP / "tools/mksources"))
        pack = module["pack_sources"]
        old_limit = pack.__globals__["LIMIT"]
        self.addCleanup(pack.__globals__.__setitem__, "LIMIT", old_limit)
        pack.__globals__["LIMIT"] = 2200
        real_replace = os.replace
        for failing in ("andesite-1.0-sources-2.tar", "andesite-1.0-sources.txt"):
            with self.subTest(failing=failing):
                def fail_replace(src, dst, *args, _failing=failing, **kwargs):
                    if Path(dst).name == _failing:
                        raise OSError(f"simulated publish failure on {_failing}")
                    return real_replace(src, dst, *args, **kwargs)
                with mock.patch("os.replace", side_effect=fail_replace):
                    with self.assertRaisesRegex(OSError, "simulated publish failure"):
                        pack(self.out, found)
                for name, data in old_files.items():
                    self.assertEqual((self.out / name).read_bytes(), data, name)
                self.assertEqual({p.name for p in self.out.iterdir()}, set(old_files))

    def test_interrupt_after_each_filesystem_change_restores_the_set(self):
        # The kernel may have changed the name when Python delivers a signal,
        # before the caller has had a chance to record a successful operation.
        digest = self.source("alpha.tar", b"new source")
        found = [(SimpleNamespace(name="alpha", version="1.0"), [(self.sources / "alpha.tar", digest)])]
        pack = runpy.run_path(str(TOP / "tools/mksources"))["pack_sources"]
        part = "andesite-1.0-sources-1.tar"
        stale = "andesite-1.0-sources-2.tar"
        listing = "andesite-1.0-sources.txt"
        replace, unlink = os.replace, Path.unlink
        for name, exists in ((part, True), (part, False), (listing, True), (stale, True)):
            with self.subTest(name=name, exists=exists), tempfile.TemporaryDirectory(dir=self.root) as work:
                out = Path(work)
                old = {part: b"old part", listing: b"old listing", stale: b"old second part"}
                if not exists:
                    old = {}
                for path, data in old.items():
                    (out / path).write_bytes(data)

                def interrupt_replace(src, dst):
                    replace(src, dst)
                    if dst == out / name:
                        raise KeyboardInterrupt

                def interrupt_unlink(path, **kwargs):
                    unlink(path, **kwargs)
                    if path == out / stale and name == stale:
                        raise KeyboardInterrupt

                with mock.patch("os.replace", interrupt_replace), mock.patch.object(Path, "unlink", interrupt_unlink):
                    with self.assertRaises(KeyboardInterrupt):
                        pack(out, found)
                self.assertEqual({p.name: p.read_bytes() for p in out.iterdir()}, old)

    def test_interrupted_writer_cannot_undo_a_second_writer(self):
        pack = runpy.run_path(str(TOP / "tools/mksources"))["pack_sources"]
        self.out.mkdir()
        found = {}
        for rev in ("original", "first", "second"):
            folder = self.root / rev
            folder.mkdir()
            source = folder / "file.tar"
            source.write_bytes(rev.encode())
            found[rev] = [(SimpleNamespace(name="demo", version=rev),
                           [(source, hashlib.sha256(rev.encode()).hexdigest())])]
        pack(self.out, found["original"])
        part = self.out / "andesite-1.0-sources-1.tar"
        first_paused, interrupt = threading.Event(), threading.Event()
        second_state = queue.Queue()
        writer = threading.local()
        replace, flock = os.replace, fcntl.flock

        def pause_after_replace(src, dst):
            replace(src, dst)
            if dst == part and writer.name == "first":
                first_paused.set()
                if not interrupt.wait(10):
                    raise TimeoutError("first writer left paused")
                raise KeyboardInterrupt

        def observe_lock(fd, mode):
            if writer.name == "second" and mode == fcntl.LOCK_EX:
                try:
                    return flock(fd, mode | fcntl.LOCK_NB)
                except BlockingIOError:
                    second_state.put("waiting")
            return flock(fd, mode)

        def run(name):
            writer.name = name
            pack(self.out, found[name])
            if name == "second":
                second_state.put("finished")

        with mock.patch("os.replace", pause_after_replace), mock.patch("fcntl.flock", observe_lock), \
                ThreadPoolExecutor(2) as pool:
            first = pool.submit(run, "first")
            try:
                self.assertTrue(first_paused.wait(10))
                second = pool.submit(run, "second")
                # Wait for real lock contention or for an unprotected writer
                # to finish, without guessing how long either operation takes.
                self.assertIn(second_state.get(timeout=10), ("waiting", "finished"))
            finally:
                interrupt.set()
            with self.assertRaises(KeyboardInterrupt):
                first.result(timeout=10)
            second.result(timeout=10)
        with tarfile.open(part) as archive:
            payload = archive.extractfile("sources/file.tar").read()
        self.assertEqual(payload, b"second")
        listing = (self.out / "andesite-1.0-sources.txt").read_text().splitlines()
        self.assertEqual(listing[-1], f"{hashlib.sha256(payload).hexdigest()}  file.tar  demo second")

    def test_pack_failure_on_stale_file_or_content_record_preserves_the_previous_set(self):
        # Fixed inputs from two ordinary revisions exercise the packing stage
        # independently of fetching, with no network or concurrent processes.
        src = self.sources / "alpha.tar"
        reference = self.root / "reference.tar"
        for path, payload in ((src, b"A"), (reference, b"B")):
            with tarfile.open(path, "w") as t:
                info = tarfile.TarInfo("alpha/README")
                info.size = len(payload)
                t.addfile(info, io.BytesIO(payload))
        self.out.mkdir()
        old_tar = self.out / "andesite-1.0-sources-1.tar"
        old_list = self.out / "andesite-1.0-sources.txt"
        old_tar.write_bytes(b"previous archive")
        old_list.write_bytes(b"previous listing")

        pack = runpy.run_path(str(TOP / "tools/mksources"))["pack_sources"]
        recipe = SimpleNamespace(name="alpha", version="1.0")
        for pin in (andesite.sha256_file(reference), andesite.CONTENT + andesite.content_hash(reference)):
            with self.subTest(pin=pin):
                with self.assertRaisesRegex(andesite.Error, "alpha.tar: packed source"):
                    pack(self.out, [(recipe, [(src, pin)])])
                self.assertEqual(old_tar.read_bytes(), b"previous archive")
                self.assertEqual(old_list.read_bytes(), b"previous listing")
                self.assertEqual(set(self.out.iterdir()), {old_tar, old_list})

    def test_source_replaced_by_a_directory_between_fetch_and_pack(self):
        digest = self.source("alpha.tar", b"upstream")
        src = self.sources / "alpha.tar"
        recipe = SimpleNamespace(name="alpha", version="1.0")
        found = [(recipe, [(src, digest)])]
        src.unlink()
        src.mkdir()
        self.out.mkdir()
        pack = runpy.run_path(str(TOP / "tools/mksources"))["pack_sources"]
        with self.assertRaisesRegex(andesite.Error, "alpha.tar: not a regular file"):
            pack(self.out, found)
        self.assertTrue(src.is_dir())
        self.assertFalse(list(self.out.iterdir()))

    def test_unreadable_source_between_fetch_and_pack_is_a_clean_error(self):
        digest = self.source("alpha.tar", b"upstream")
        src = self.sources / "alpha.tar"
        recipe = SimpleNamespace(name="alpha", version="1.0")
        found = [(recipe, [(src, digest)])]
        self.out.mkdir()
        old_tar = self.out / "andesite-1.0-sources-1.tar"
        old_list = self.out / "andesite-1.0-sources.txt"
        old_tar.write_bytes(b"previous archive")
        old_list.write_text("previous listing\n")
        pack = runpy.run_path(str(TOP / "tools/mksources"))["pack_sources"]
        for kind in ("missing", "broken-link"):
            with self.subTest(kind=kind):
                src.unlink(missing_ok=True)
                if kind == "broken-link":
                    src.symlink_to(self.sources / "absent.tar")
                with self.assertRaisesRegex(andesite.Error, r"alpha\.tar: cannot read source archive"):
                    pack(self.out, found)
                self.assertEqual(old_tar.read_bytes(), b"previous archive")
                self.assertEqual(old_list.read_text(), "previous listing\n")
                self.assertEqual(sorted(p.name for p in self.out.iterdir()),
                                 ["andesite-1.0-sources-1.tar", "andesite-1.0-sources.txt"])

    def test_failed_pack_keeps_the_old_release_and_cleans_up(self):
        alpha = self.source("alpha.tar.zst", b"alpha archive\n")
        self.recipe("alpha", "https://example.invalid/alpha.tar.zst", alpha)
        self.out.mkdir()
        old_tar = self.out / "andesite-1.0-sources-1.tar"
        old_list = self.out / "andesite-1.0-sources.txt"
        old_tar.write_bytes(b"old complete archive\n")
        old_list.write_text("old complete list\n")

        script = r'''
import importlib.util, sys, tarfile
from importlib.machinery import SourceFileLoader
spec = importlib.util.spec_from_loader("mksources", SourceFileLoader("mksources", sys.argv[1]))
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
original = tarfile.TarFile.addfile
def fail(self, *args, **kwargs):
    original(self, *args, **kwargs)
    raise OSError("No space left on device")
tarfile.TarFile.addfile = fail
sys.argv = ["mksources", sys.argv[2]]
try:
    mod.main()
except OSError:
    sys.exit(9)
'''
        r = subprocess.run(
            [sys.executable, "-B", "-c", script, str(TOP / "tools/mksources"), str(self.out)],
            env=self.env, cwd=TOP, text=True, capture_output=True, timeout=30)
        self.assertEqual(r.returncode, 9, r.stdout + r.stderr)
        self.assertEqual(old_tar.read_bytes(), b"old complete archive\n")
        self.assertEqual(old_list.read_text(), "old complete list\n")
        self.assertEqual(sorted(p.name for p in self.out.iterdir()),
                         ["andesite-1.0-sources-1.tar", "andesite-1.0-sources.txt"])

    def test_non_directory_output_path_is_a_clean_error(self):
        existing = self.root / "outfile"
        existing.write_text("not a directory\n")
        parent_file = self.root / "parent-file"
        parent_file.write_text("not a directory\n")
        for path, problem in ((existing, str(existing)), (parent_file / "out", "parent-file/out")):
            with self.subTest(path=path):
                output = self.run_tool(path, status=1)
                self.assertNotIn("Traceback", output)
                self.assertIn(problem, output)
                self.assertIn("directory", output)

    def test_same_source_with_different_cache_mtime_and_mode_packs_identically(self):
        digest = self.source("alpha.tar", b"same source bytes\n")
        self.recipe("alpha", "https://example.invalid/alpha.tar", digest)
        source = self.sources / "alpha.tar"
        os.utime(source, ns=(1_000_000_000_123_456_789, 1_000_000_000_123_456_789))
        source.chmod(0o600)
        self.run_tool(self.out)
        part = self.out / "andesite-1.0-sources-1.tar"
        listing = self.out / "andesite-1.0-sources.txt"
        first_tar, first_listing = part.read_bytes(), listing.read_bytes()

        os.utime(source, ns=(1_700_000_000_987_654_321, 1_700_000_000_987_654_321))
        source.chmod(0o755)
        self.run_tool(self.out)
        self.assertEqual(part.read_bytes(), first_tar)
        self.assertEqual(listing.read_bytes(), first_listing)
        with tarfile.open(part) as tar:
            member = tar.getmember("sources/alpha.tar")
            self.assertEqual(member.mtime, int(andesite.distro_conf()["SOURCE_DATE_EPOCH"]))
            self.assertEqual(member.mode, 0o644)

    def test_inaccessible_output_path_is_a_clean_error(self):
        main = runpy.run_path(str(TOP / "tools/mksources"))["main"]
        # Some pathlib versions propagate stat errors from exists() or
        # is_dir(). Simulate those failures portably, without changing modes
        # on any directory, and prove no source lookup or output creation.
        for failing in ("exists", "is_dir"):
            with (
                self.subTest(failing=failing),
                mock.patch.object(sys, "argv", ["mksources", str(self.out)]),
                mock.patch.object(Path, "exists", return_value=True),
                mock.patch.object(Path, failing, side_effect=PermissionError(errno.EACCES, "Permission denied")),
                mock.patch.object(Path, "mkdir") as mkdir,
                mock.patch.object(andesite, "all_recipes") as recipes,
            ):
                with self.assertRaises(andesite.Error) as raised:
                    main()
                self.assertIn(str(self.out), str(raised.exception))
                self.assertIn("Permission denied", str(raised.exception))
                mkdir.assert_not_called()
                recipes.assert_not_called()
        self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
