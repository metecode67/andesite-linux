#!/usr/bin/env python3
"""Exercise mkrepo --check with small, isolated package repositories."""
import hashlib
import io
import os
import runpy
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402
SHARED = "usr/bin/shared"


class Repository(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-mkrepo.")
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        self.repo = self.build / "repo"
        self.repo.mkdir()

    def pkg(self, name, version="1-1", conflicts=(), provides=(), kind="f",
            depend=(), soname=(), needs=(), path=SHARED, extra_manifest="",
            raw_manifest=None):
        data = b"example\n" if kind == "f" else b""
        info = (f"name = {name}\nversion = {version}\narch = x86_64\n"
                f"summary = test {name}\nsize = {len(data)}\n"
                + "".join(f"conflict = {c}\n" for c in conflicts)
                + "".join(f"provide = {p}\n" for p in provides)
                + "".join(f"depend = {d}\n" for d in depend)
                + "".join(f"soname = {s}\n" for s in soname)
                + "".join(f"needs = {n}\n" for n in needs))
        manifest = "d\t0755\t0\t-\tusr\nd\t0755\t0\t-\tusr/bin\n"
        if kind == "f":
            manifest += f"f\t0644\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\t{path}\n"
        else:
            manifest += f"d\t0755\t0\t-\t{path}\n"
        manifest += extra_manifest
        if raw_manifest is None:
            raw_manifest = manifest.encode()
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode="w") as tar:
            for path, contents in ((".PKGINFO", info.encode()), (".FILES", raw_manifest),
                                   ("usr", None), ("usr/bin", None), (SHARED, data if kind == "f" else None)):
                entry = tarfile.TarInfo(path)
                if contents is None:
                    entry.type = tarfile.DIRTYPE
                    entry.mode = 0o755
                    tar.addfile(entry)
                else:
                    entry.size = len(contents)
                    tar.addfile(entry, io.BytesIO(contents))
        with (self.repo / f"{name}-{version}.x86_64.qpk").open("wb") as out:
            subprocess.run(["zstd", "-qc"], input=raw.getvalue(), stdout=out, check=True)

    def run_mkrepo(self, timeout=30):
        return subprocess.run([str(TOP / "tools/mkrepo"), "--check", str(self.repo)],
                              env=dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1"),
                              text=True, capture_output=True, timeout=timeout)

    def test_app_icons_rejects_a_custom_repository_before_writing(self):
        custom = self.build / "custom"
        custom.mkdir()
        result = subprocess.run(
            [str(TOP / "tools/mkrepo"), "--app-icons", str(custom)],
            env=dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1"),
            text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("--app-icons", result.stderr)
        self.assertEqual(list(custom.iterdir()), [])
        self.assertEqual(list(self.repo.iterdir()), [])

    def test_app_icons_still_runs_on_the_default_repository(self):
        result = subprocess.run(
            [str(TOP / "tools/mkrepo"), "--app-icons"],
            env=dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1"),
            text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue((self.repo / "andesite.db").is_file())

    def check_repo(self, ok, message=None):
        run = self.run_mkrepo()
        self.assertEqual(run.returncode, 0 if ok else 1, run.stdout + run.stderr)
        if not ok:
            self.assertIn(message or f"/{SHARED}", run.stdout)
        return run.stdout

    def test_reject_nonregular_archive_without_changing_index(self):
        self.pkg("a")
        self.check_repo(True)
        index = self.repo / "andesite.db"
        cache = self.repo / ".cache.json"
        original = (index.read_bytes(), cache.read_bytes())
        invalid = self.repo / "broken-1-1.x86_64.qpk"

        for make in (os.mkfifo, Path.mkdir):
            with self.subTest(kind=make.__name__):
                make(invalid)
                try:
                    result = self.run_mkrepo(timeout=5)
                    self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                    self.assertIn(invalid.name, result.stderr)
                    self.assertIn("not a regular file", result.stderr)
                    self.assertEqual((index.read_bytes(), cache.read_bytes()), original)
                finally:
                    if invalid.is_dir():
                        invalid.rmdir()
                    else:
                        invalid.unlink()

    def test_archive_replaced_by_fifo_after_initial_stat(self):
        self.pkg("a")
        self.check_repo(True)
        index = self.repo / "andesite.db"
        cache = self.repo / ".cache.json"
        original = (index.read_bytes(), cache.read_bytes())
        self.pkg("b")
        victim = self.repo / "b-1-1.x86_64.qpk"
        # Simulate a concurrent external change just after the indexer's stat,
        # before it attempts to touch the archive. Do not depend on timing.
        script = r"""
import os, runpy, sys
from pathlib import Path
from unittest.mock import patch
tool, repo, victim = sys.argv[1:]
victim = Path(victim)
old_stat = Path.stat
replaced = False
def swapping_stat(self, *args, **kwargs):
    global replaced
    result = old_stat(self, *args, **kwargs)
    if self == victim and not replaced:
        replaced = True
        self.rename(self.with_suffix(".saved"))
        os.mkfifo(self)
    return result
sys.argv = [tool, "--check", repo]
with patch.object(Path, "stat", swapping_stat):
    runpy.run_path(tool, run_name="__main__")
"""
        result = subprocess.run(
            [sys.executable, "-B", "-c", script, str(TOP / "tools/mkrepo"), str(self.repo), str(victim)],
            env=dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1"),
            text=True, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("not a regular file", result.stderr)
        self.assertIn(victim.name, result.stderr)
        self.assertTrue(victim.is_fifo())
        self.assertEqual((index.read_bytes(), cache.read_bytes()), original)

    def test_regular_archive_symlink_still_works(self):
        self.pkg("a")
        archive = self.repo / "a-1-1.x86_64.qpk"
        shared = self.build / "shared.qpk"
        archive.rename(shared)
        archive.symlink_to(shared)
        self.check_repo(True)
        self.assertIn(f"file = {archive.name}\n", (self.repo / "andesite.db").read_text())
        self.assertIn(f"sha256 = {hashlib.sha256(shared.read_bytes()).hexdigest()}\n",
                      (self.repo / "andesite.db").read_text())

    def test_serial_survives_a_clock_correction(self):
        db = self.repo / "andesite.db"
        future = 1 << 40
        db.write_text(f"serial = {future}\n\n")
        self.pkg("a")
        self.check_repo(True)
        first = db.read_bytes()
        self.assertEqual(first.splitlines()[0], f"serial = {future + 1}".encode())
        self.check_repo(True)
        self.assertEqual(db.read_bytes(), first)

        # A second change still has to advance while the clock is behind.
        self.pkg("a", version="2-1")
        self.check_repo(True)
        self.assertEqual(db.read_text().splitlines()[0], f"serial = {future + 2}")

    def test_two_writes_in_one_second(self):
        db = self.repo / "andesite.db"
        with patch.dict(os.environ, ANDESITE_UNSIGNED="1"), patch.object(andesite.time, "time", return_value=1234):
            andesite.update_index(self.repo)
            self.assertEqual(db.read_text(), "serial = 1234\n\n")
            self.pkg("a")
            andesite.update_index(self.repo)
            self.assertEqual(db.read_text().splitlines()[0], "serial = 1235")
        unchanged = db.read_bytes()
        self.check_repo(True)
        self.assertEqual(db.read_bytes(), unchanged)

    def test_exhausted_serial_preserves_the_previous_index(self):
        db = self.repo / "andesite.db"
        original = f"serial = {2**64 - 1}\n\n"
        db.write_text(original)
        self.check_repo(True)  # No change, no need for a new serial.
        self.pkg("a")
        run = self.run_mkrepo()
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn("serial", run.stderr)
        self.assertEqual(db.read_text(), original)

    def test_invalid_serial_is_not_silently_reset(self):
        db = self.repo / "andesite.db"
        self.pkg("a")
        for serial in ("unknown", str(2**64)):
            with self.subTest(serial=serial):
                original = f"serial = {serial}\n\n"
                db.write_text(original)
                run = self.run_mkrepo()
                self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                self.assertIn("invalid repository index serial", run.stderr)
                self.assertEqual(db.read_text(), original)

    def test_every_pair_of_file_owners(self):
        self.pkg("a", conflicts=("b", "c"))
        self.pkg("b")
        self.pkg("c")
        out = self.check_repo(False)
        self.assertIn(f"c: /{SHARED} is also in b", out)

    def test_file_and_directory_ownership(self):
        self.pkg("a", kind="d", conflicts=("c",))
        self.pkg("b", kind="d")
        self.pkg("c")
        out = self.check_repo(False)
        self.assertIn(f"c: /{SHARED} is also in b (as a directory)", out)
        self.assertNotIn(f"c: /{SHARED} is also in a", out)

    def test_shared_directories_ok(self):
        self.pkg("a", kind="d")
        self.pkg("b", kind="d")
        self.check_repo(True)

    def test_conflicting_file_and_directory_ok(self):
        self.pkg("a")
        self.pkg("b", kind="d", conflicts=("a",))
        self.check_repo(True)

    def test_conflict_version_must_match(self):
        self.pkg("a", conflicts=("b<2",))
        self.pkg("b", version="2-1")
        self.check_repo(False)

    def test_conflict_version_matches(self):
        self.pkg("a", conflicts=("b>=2",))
        self.pkg("b", version="2-1")
        self.check_repo(True)

    def test_conflict_can_name_virtual_provider(self):
        self.pkg("a", conflicts=("implementation>=2",))
        self.pkg("b", provides=("implementation=3",))
        self.check_repo(True)

    def test_unversioned_provider_does_not_match_versioned_conflict(self):
        self.pkg("a", conflicts=("implementation>=2",))
        self.pkg("b", provides=("implementation",))
        self.check_repo(False)

    def test_malformed_manifest_is_reported_without_traceback(self):
        for line in ("extra\n", "x\t0644\t0\t-\tusr/bin/other\n",
                     "f\t0644\t0\tusr/bin/other\n", "f\t0644\t0\t-\tusr/bin/other\textra\n"):
            with self.subTest(line=line):
                self.pkg("a", extra_manifest=line)
                run = self.run_mkrepo()
                self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                self.assertIn("a: malformed file list", run.stderr)
                self.assertNotIn("Traceback", run.stderr)

    def test_unsafe_manifest_paths_are_rejected_before_conflicts(self):
        for path in ("/" + SHARED, "usr/../bin/shared", "usr//bin/shared", "usr/bin/shared/", ""):
            with self.subTest(path=path):
                self.pkg("a", path=path)
                self.pkg("b")
                run = self.run_mkrepo()
                self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                self.assertIn("a: unsafe path", run.stderr)
                self.assertNotIn("Traceback", run.stderr)

    def test_non_utf8_manifest_is_reported_cleanly(self):
        self.pkg("a", raw_manifest=b"f\t0644\t0\t-\tusr/bin/bad\xff\n")
        run = self.run_mkrepo()
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn("a: malformed file list", run.stderr)
        self.assertNotIn("Traceback", run.stderr)

    def test_malformed_conflict_is_rejected_without_shared_paths(self):
        self.pkg("a", conflicts=("bad==2",), path="usr/share/a")
        run = self.run_mkrepo()
        self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
        self.assertIn("a: bad conflict 'bad==2'", run.stderr)
        self.assertNotIn("Traceback", run.stderr)

    def test_manifest_read_ahead_is_bounded(self):
        with patch.object(andesite, "main", lambda func: None):
            module = runpy.run_path(str(TOP / "tools/mkrepo"))
        names = [f"pkg{i:02d}" for i in range(40)]
        index = SimpleNamespace(pkgs={n: {"file": [n + ".qpk"]} for n in reversed(names)})
        with patch.object(andesite, "read_meta", return_value="d\t0755\t0\t-\tusr\n") as read:
            manifests = iter(module["read_manifests"](self.repo, index))
            first = next(manifests)
            # A paused consumer must not leave a whole repository queued in RAM.
            self.assertLessEqual(read.call_count, 4)
            self.assertEqual([first[0], *(name for name, _ in manifests)], names)
            self.assertEqual(read.call_count, len(names))

    def test_manifests_are_read_concurrently_in_package_order(self):
        for name in ("a", "b", "c"):
            self.pkg(name)
        env = dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1")
        prepared = subprocess.run([str(TOP / "tools/mkrepo"), str(self.repo)], env=env,
                                  text=True, capture_output=True, timeout=30)
        self.assertEqual(prepared.returncode, 0, prepared.stdout + prepared.stderr)

        with patch.object(andesite, "main", lambda func: None):
            module = runpy.run_path(str(TOP / "tools/mkrepo"))
        real = andesite.read_meta
        lock = threading.Lock()
        active = peak = 0
        overlap = False
        barrier = threading.Barrier(3, timeout=1.0)

        def delayed(archive, member, *args):
            nonlocal active, peak, overlap
            if member != ".FILES":
                return real(archive, member, *args)
            with lock:
                active += 1
                peak = max(peak, active)
            try:
                barrier.wait()
                overlap = True
                return real(archive, member, *args)
            finally:
                with lock:
                    active -= 1

        index = andesite.Index(self.repo / andesite.DB)
        with patch.object(andesite, "read_meta", side_effect=delayed):
            problems = module["file_conflicts"](self.repo, index)
        self.assertTrue(overlap, "manifests were not read concurrently")
        self.assertGreaterEqual(peak, 2)
        self.assertEqual(problems, [
            "b: /usr/bin/shared is also in a",
            "c: /usr/bin/shared is also in a",
            "c: /usr/bin/shared is also in b",
        ])

    def test_absent_dependency_fails(self):
        self.pkg("a", kind="d", depend=("absent",))
        self.check_repo(False, "a: dependency absent is not in the repository")

    def test_too_old_dependency_fails(self):
        self.pkg("a", kind="d", depend=("b>=2",))
        self.pkg("b", version="1-1", kind="d")
        self.check_repo(False, "a: dependency b>=2 is not in the repository")

    def test_dependency_satisfied_by_package_passes(self):
        self.pkg("a", kind="d", depend=("b>=2",))
        self.pkg("b", version="2-1", kind="d")
        out = self.check_repo(True)
        self.assertNotIn("not in the repository", out)

    def test_dependency_satisfied_by_versioned_provider_passes(self):
        self.pkg("a", kind="d", depend=("backend>=2",))
        self.pkg("b", kind="d", provides=("backend=2",))
        out = self.check_repo(True)
        self.assertNotIn("not in the repository", out)

    def test_missing_soname_fails(self):
        self.pkg("a", kind="d", needs=("libmissing.so.1",))
        self.check_repo(False, "a: needs libmissing.so.1, which no package provides")

    def test_needed_soname_from_another_package_passes(self):
        self.pkg("a", kind="d", depend=("b",), needs=("libprovided.so.1",))
        self.pkg("b", kind="d", soname=("libprovided.so.1",))
        out = self.check_repo(True)
        self.assertNotIn("which no package provides", out)


if __name__ == "__main__":
    unittest.main()
