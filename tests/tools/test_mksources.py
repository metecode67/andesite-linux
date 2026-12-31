#!/usr/bin/env python3
"""Exercise tools/mksources with small local recipes and source archives."""
import hashlib
import io
import os
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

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


if __name__ == "__main__":
    unittest.main()
