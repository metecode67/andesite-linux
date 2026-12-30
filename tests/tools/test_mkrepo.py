#!/usr/bin/env python3
"""Exercise mkrepo --check with small, isolated package repositories."""
import hashlib
import io
import os
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
SHARED = "usr/bin/shared"


class FileConflicts(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-mkrepo.")
        self.addCleanup(tmp.cleanup)
        self.build = Path(tmp.name)
        self.repo = self.build / "repo"
        self.repo.mkdir()

    def pkg(self, name, version="1-1", conflicts=(), provides=(), kind="f"):
        data = b"example\n" if kind == "f" else b""
        info = (f"name = {name}\nversion = {version}\narch = x86_64\n"
                f"summary = test {name}\nsize = {len(data)}\n"
                + "".join(f"conflict = {c}\n" for c in conflicts)
                + "".join(f"provide = {p}\n" for p in provides))
        manifest = "d\t0755\t0\t-\tusr\nd\t0755\t0\t-\tusr/bin\n"
        if kind == "f":
            manifest += f"f\t0644\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\t{SHARED}\n"
        else:
            manifest += f"d\t0755\t0\t-\t{SHARED}\n"
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode="w") as tar:
            for path, contents in ((".PKGINFO", info.encode()), (".FILES", manifest.encode()),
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

    def check_repo(self, ok):
        run = subprocess.run([str(TOP / "tools/mkrepo"), "--check", str(self.repo)],
                             env=dict(os.environ, ANDESITE_BUILD=str(self.build), ANDESITE_UNSIGNED="1"),
                             text=True, capture_output=True, timeout=30)
        self.assertEqual(run.returncode, 0 if ok else 1, run.stdout + run.stderr)
        if not ok:
            self.assertIn(f"/{SHARED}", run.stdout)
        return run.stdout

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


if __name__ == "__main__":
    unittest.main()
