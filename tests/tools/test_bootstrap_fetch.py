#!/usr/bin/env python3
"""Exercise the bootstrap source cache via stage0's headers step, without network or root."""
import hashlib
import os
import shutil
import signal
import subprocess
import tarfile
import tempfile
import time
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
        for name in ("common.sh", "stage0.sh", "stage1.sh"):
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

    def stage0(self, ok, jobs="1"):
        p = subprocess.run([str(self.top / "bootstrap/stage0.sh")], cwd=self.top,
                           env={**os.environ, "MAKEFLAGS": "", "ANDESITE_BUILD": self.build.name,
                                "ANDESITE_JOBS": jobs}, capture_output=True,
                           text=True, timeout=15)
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

    def slow_curl(self):
        """A curl stand-in that writes a partial archive and waits to be stopped."""
        bindir = self.top / "fake-bin"
        bindir.mkdir()
        curls = self.top / "curls"
        curl = bindir / "curl"
        curl.write_text(
            "#!/bin/sh\n"
            "out=\n"
            "while [ $# -gt 0 ]; do case $1 in -o) out=$2; shift 2;; *) shift;; esac; done\n"
            'printf partial >"$out"\n'
            f'echo $$ >>"{curls}"\n'
            "exec sleep 30\n")
        curl.chmod(0o755)
        env = {**os.environ, "PATH": str(bindir) + os.pathsep + os.environ["PATH"],
               "MAKEFLAGS": "", "ANDESITE_BUILD": self.build.name, "ANDESITE_JOBS": "1"}
        return curls, env

    def wait_until(self, condition, message):
        end = time.monotonic() + 5
        while not condition():
            if time.monotonic() >= end:
                self.fail(message)
            time.sleep(0.02)

    def stop(self, proc, curls):
        proc.kill()
        proc.wait()
        if curls.exists():
            for pid in map(int, curls.read_text().split()):
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass

    def test_interrupted_download_stops_and_cleans_up(self):
        curls, env = self.slow_curl()
        proc = subprocess.Popen([str(self.top / "bootstrap/stage0.sh")], cwd=self.top, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                start_new_session=True)
        self.addCleanup(self.stop, proc, curls)
        self.wait_until(curls.exists, "the download did not start")
        self.wait_until(lambda: list(self.cache.parent.glob(".linux-1.tar.part.*")),
                        "the partial download was not created")
        proc.terminate()
        out, err = proc.communicate(timeout=5)
        self.assertNotEqual(proc.returncode, 0, out + err)
        self.assertFalse((self.stamps / "headers").exists())
        self.assertEqual(list(self.cache.parent.iterdir()), [])

    def test_interrupted_stage1_stops_both_parallel_steps(self):
        curls, env = self.slow_curl()
        (self.build / "stage0/.stamps/check").touch()
        (self.build / "stage1/usr/bin").mkdir(parents=True)
        stamps = self.build / "stage1.stamps"
        stamps.mkdir()
        for name in ("skeleton", "gcc", "coreutils", "findutils", "grep", "sed", "gawk",
                     "diffutils", "tar", "gzip", "xz", "patch", "m4", "bzip2", "zstd",
                     "perl", "flex", "bison", "pkgconf", "check"):
            (stamps / name).touch()
        (self.top / "bootstrap/sources.list").write_text(
            "binutils-2.47.tar.xz file:///nonexistent/binutils " + "0" * 64 + "\n"
            "make-4.4.1.tar.gz file:///nonexistent/make " + "0" * 64 + "\n")
        proc = subprocess.Popen([str(self.top / "bootstrap/stage1.sh")], cwd=self.top, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                start_new_session=True)
        self.addCleanup(self.stop, proc, curls)
        self.wait_until(lambda: curls.exists() and len(curls.read_text().split()) == 2,
                        "the parallel downloads did not start")
        self.wait_until(lambda: len(list(self.cache.parent.glob(".*.part.*"))) == 2,
                        "the partial downloads were not created")
        proc.terminate()
        out, err = proc.communicate(timeout=5)
        self.assertNotEqual(proc.returncode, 0, out + err)
        self.assertFalse((stamps / "make").exists())
        self.assertFalse((stamps / "binutils").exists())
        self.assertEqual(list(self.cache.parent.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
