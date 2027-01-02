"""The package writer keeps its sorted path names, metadata and hardlinks."""
import hashlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


@unittest.skipUnless(shutil.which("zstd"), "needs zstd")
class PackPaths(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-pack-paths.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.tree = self.root / "pkg"
        self.tree.mkdir()
        self.repo = self.root / "repo"
        self.repo.mkdir()
        recipe = self.root / "recipe"
        recipe.mkdir()
        self.builder = a.Builder.__new__(a.Builder)
        self.builder.w = self.root
        self.builder.epoch = 1600000000
        self.builder.conf = {"DISTRO_ARCH": "x86_64"}
        self.builder.r = SimpleNamespace(name="fixture", summary="fixture", url="https://example.invalid/",
                                         license="MIT", fullversion="1.0-1", dir=recipe,
                                         vars={k: [] for k in ("depends", "provides", "conflicts",
                                                               "replaces", "conffiles")})
        self.builder.index = SimpleNamespace(pkgs={})
        self.builder.recipe_hash = "0" * 64
        self.builder.log = lambda _message: None
        self.builder.warn = lambda _message: None
        self.made = {"fixture": {"provides": set(), "needs": set()}}

    def file(self, name, content):
        p = self.tree / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(content)
        p.chmod(0o644)
        return p

    def pack(self):
        with mock.patch.object(a, "REPO", self.repo):
            _, out = self.builder.pack("fixture", self.tree, self.made)
        return out

    def test_one_relative_path_per_member_preserves_order_and_archive_metadata(self):
        original = self.file("usr/lib/z-original", b"shared bytes")
        (self.tree / "usr/bin").mkdir()
        alias = self.tree / "usr/bin/a hard"
        os.link(original, alias)
        self.file("usr/bin/Z", b"upper")
        self.file("usr/bin/é", b"utf8")
        (self.tree / "usr/bin/b-link").symlink_to("Z")
        self.file("usr/share/doc/space dir/README", b"readme")
        (self.tree / "usr/share/doc/dir-link").symlink_to("space dir", target_is_directory=True)
        expected = sorted(["usr", "usr/bin", "usr/bin/Z", "usr/bin/a hard", "usr/bin/b-link", "usr/bin/é",
                           "usr/lib", "usr/lib/z-original", "usr/share", "usr/share/doc",
                           "usr/share/doc/dir-link", "usr/share/doc/space dir", "usr/share/doc/space dir/README"])

        calls = []
        relative = Path.relative_to

        def track(path, *args, **kwargs):
            rel = relative(path, *args, **kwargs)
            if args == (self.tree,):
                calls.append(rel.as_posix())
            return rel

        with mock.patch.object(Path, "relative_to", track):
            out = self.pack()
        compressed = out.read_bytes()
        self.assertEqual(self.pack().read_bytes(), compressed)
        raw = subprocess.check_output(["zstd", "-dq", "-c", str(out)])
        with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as tar:
            self.assertEqual(tar.getnames(), [".PKGINFO", ".FILES", *expected])
            info = tar.extractfile(".PKGINFO").read().decode().splitlines()
            self.assertEqual([x for x in info if x.startswith("command = ")],
                             [f"command = {x}" for x in ("Z", "a hard", "b-link", "é")])
            manifest = [x.split("\t") for x in tar.extractfile(".FILES").read().decode().splitlines()]
            self.assertEqual([x[4] for x in manifest], expected)
            rows = {x[4]: x[:4] + x[5:] for x in manifest}
            digest = hashlib.sha256(b"shared bytes").hexdigest()
            self.assertEqual(rows["usr/bin/a hard"], ["f", "0644", "12", digest])
            self.assertEqual(rows["usr/lib/z-original"], rows["usr/bin/a hard"])
            self.assertTrue(tar.getmember("usr/bin/a hard").isreg())
            self.assertTrue(tar.getmember("usr/lib/z-original").islnk())
            self.assertEqual(tar.getmember("usr/lib/z-original").linkname, "usr/bin/a hard")
            self.assertEqual(tar.extractfile("usr/lib/z-original").read(), b"shared bytes")
            self.assertTrue(tar.getmember("usr/share/doc/dir-link").issym())
            self.assertEqual(tar.getmember("usr/share/doc/dir-link").linkname, "space dir")
        self.assertCountEqual(calls, expected)

    def test_path_validation_and_special_files_are_still_rejected(self):
        cases = ("usr/bad\nname", "usr/build-link", "usr/fifo")
        expected = ("control character", "points into the build tree", "special file")
        for name, error in zip(cases, expected):
            with self.subTest(name=name):
                p = self.tree / name
                p.parent.mkdir(exist_ok=True)
                if name.endswith("build-link"):
                    p.symlink_to(self.root / "private")
                elif name.endswith("fifo"):
                    os.mkfifo(p)
                else:
                    p.touch()
                try:
                    with self.assertRaisesRegex(a.Error, error):
                        self.pack()
                    self.assertEqual(list(self.repo.iterdir()), [])
                finally:
                    p.unlink()


if __name__ == "__main__":
    unittest.main()
