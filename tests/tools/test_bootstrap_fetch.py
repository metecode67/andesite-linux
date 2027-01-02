#!/usr/bin/env python3
"""Exercise the bootstrap source cache via stage0's headers step, without network or root."""
import hashlib
import os
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]


class BootstrapFetch(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-bootstrap.")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        scripts = self.top / "bootstrap"
        scripts.mkdir()
        for name in ("common.sh", "stage0.sh"):
            shutil.copy2(TOP / "bootstrap" / name, scripts / name)
        shutil.copy2(TOP / "distro.conf", self.top / "distro.conf")

        # Only the headers step should run. Use a tiny archive whose Makefile
        # implements headers_install rather than downloading or compiling Linux.
        tree = self.top / "linux-1"
        tree.mkdir()
        (tree / "Makefile").write_text(
            'headers_install:\n\tmkdir -p "$(INSTALL_HDR_PATH)/include"\n'
            '\tcp fixture.h "$(INSTALL_HDR_PATH)/include/"\n')
        (tree / "fixture.h").write_text("/* fixture */\n")
        self.upstream = self.top / "linux-1.tar"
        with tarfile.open(self.upstream, "w") as tar:
            tar.add(tree, arcname=tree.name)
        self.archive = self.upstream.read_bytes()
        digest = hashlib.sha256(self.archive).hexdigest()
        (scripts / "sources.list").write_text(f"linux-1.tar {self.upstream.as_uri()} {digest}\n")
        self.build = self.top / "output"
        self.stamps = self.build / "stage0/.stamps"
        self.stamps.mkdir(parents=True)
        for name in ("binutils", "gcc-pass1", "libgcc-static", "musl", "gcc-pass2", "check"):
            (self.stamps / name).touch()
        self.cache = self.build / "sources/linux-1.tar"
        self.cache.parent.mkdir()

    def stage0(self, ok, jobs="1", env=None):
        run_env = {**os.environ, "MAKEFLAGS": "", "ANDESITE_BUILD": self.build.name,
                   "ANDESITE_JOBS": jobs, **(env or {})}
        p = subprocess.run([str(self.top / "bootstrap/stage0.sh")], cwd=self.top,
                           env=run_env, capture_output=True, text=True, timeout=15)
        self.assertEqual(p.returncode, 0 if ok else 1, p.stdout + p.stderr)
        self.assertFalse((self.top / "build").exists())
        self.assertEqual((self.stamps / "headers").exists(), ok)
        if ok:
            self.assertEqual(self.cache.read_bytes(), self.archive)
            header = self.build / "stage0/sysroot/usr/include/fixture.h"
            self.assertEqual(header.read_text(), "/* fixture */\n")
        return p.stdout + p.stderr

    def test_invalid_parallelism_is_rejected_before_building(self):
        for jobs in ("0", "-1", "1+2", "08"):
            with self.subTest(jobs=jobs):
                self.assertIn("ANDESITE_JOBS", self.stage0(False, jobs))

    def test_valid_cache_works_offline(self):
        self.cache.write_bytes(self.archive)
        self.upstream.unlink()
        self.stage0(True)

    def test_fetch_passes_timeout_and_low_speed_options(self):
        bin_dir = self.top / "bin"
        bin_dir.mkdir()
        args_file = self.top / "curl-args"
        curl = bin_dir / "curl"
        curl.write_text('''#!/bin/sh
printf '%s\\n' "$@" >"$CURL_ARGS"
out= url= prev=
for arg in "$@"; do
    [ "$prev" = "-o" ] && out=$arg
    prev=$arg
    url=$arg
done
cp -- "${url#file://}" "$out"
''')
        curl.chmod(0o755)
        self.stage0(True, env={"PATH": f"{bin_dir}:{os.environ['PATH']}", "CURL_ARGS": str(args_file)})
        args = args_file.read_text().splitlines()
        for option in ("--connect-timeout", "--speed-limit", "--speed-time"):
            self.assertIn(option, args)
            self.assertGreater(float(args[args.index(option) + 1]), 0)
        self.assertIn("--retry", args)
        self.assertEqual(self.cache.read_bytes(), self.archive)

    def test_repairs_corrupt_cache(self):
        self.cache.write_bytes(b"corrupt cache")
        self.stage0(True)

    def test_mismatched_download_does_not_poison_retry(self):
        self.upstream.write_bytes(b"bad upstream data")
        self.assertIn("sha256", self.stage0(False))
        self.assertEqual(list(self.cache.parent.iterdir()), [])
        self.upstream.write_bytes(self.archive)
        self.stage0(True)

    def test_cache_directory_does_not_keep_a_partial_download(self):
        self.cache.mkdir()
        self.stage0(False)
        self.assertTrue(self.cache.is_dir())
        self.assertEqual(list(self.cache.iterdir()), [])
        self.assertEqual(list(self.cache.parent.iterdir()), [self.cache])

    def test_failed_download_leaves_no_partial_file(self):
        self.upstream.unlink()
        self.stage0(False)
        self.assertEqual(list(self.cache.parent.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
