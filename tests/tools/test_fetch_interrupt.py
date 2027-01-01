#!/usr/bin/env python3
"""Interrupt the real threaded fetch CLI, not the test runner or a real server."""
import fcntl
import io
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class FetchInterrupt(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-fetch-interrupt.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / "build"
        self.bin = self.root / "bin"
        self.bin.mkdir()
        pkgs = self.root / "packages"
        self.names = [f"p{i}" for i in range(8)]
        for name in self.names:
            d = pkgs / name
            d.mkdir(parents=True)
            (d / "recipe.sh").write_text(
                f"name={name}\nversion=1\nrelease=1\n"
                f'sources=("http://example.invalid/{name}.dat")\nsha256=()\n')
        self.env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}",
                        ANDESITE_BUILD=str(self.build), ANDESITE_PACKAGES=str(pkgs))
        self.env.pop("ANDESITE_SOURCE_MIRROR", None)

    def curl(self, body):
        f = self.bin / "curl"
        f.write_text("#!/usr/bin/env python3\nfrom pathlib import Path\n"
                     "import os, signal, sys, time\n"
                     f"root = Path({str(self.root)!r})\n"
                     "name = sys.argv[-1].rsplit('/', 1)[-1]\n"
                     "part = Path(sys.argv[sys.argv.index('-o') + 1])\n" + body)
        f.chmod(0o755)

    def start(self, names):
        p = subprocess.Popen([TOP / "tools/fetch", "--hash", *names], env=self.env,
                             start_new_session=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        def cleanup():
            # Unblock/bound the dummy children even when run on a broken fetch.
            (self.root / "finish").touch()
            try:
                p.communicate(timeout=1)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.communicate(timeout=5)
        self.addCleanup(cleanup)
        return p

    def running_interrupt(self, group):
        self.curl("""signal.signal(signal.SIGINT, signal.SIG_DFL)
part.write_bytes(b"partial")
with (root / "attempts").open("a") as f:
    f.write(name + "\\n")
(root / (name + ".started")).touch()
while not (root / "finish").exists():
    time.sleep(.01)
part.write_bytes(b"complete")
print("200", end="")
""")
        p = self.start(self.names)
        deadline = time.monotonic() + 10
        while len(list(self.root.glob("*.started"))) != 4:
            self.assertIsNone(p.poll(), "fetch exited before four requests started")
            self.assertLess(time.monotonic(), deadline, "four requests did not start")
            time.sleep(.01)
        if group:
            os.killpg(p.pid, signal.SIGINT)
        else:
            p.terminate()  # a build runner may signal only the parent
        self.assert_stops(p)
        attempts = (self.root / "attempts").read_text().splitlines()
        self.assertCountEqual(attempts, [f"{n}.dat" for n in self.names[:4]])
        self.assertEqual(list((self.build / "sources").iterdir()), [])

    def test_ctrl_c_does_not_retry_interrupted_transfers(self):
        self.running_interrupt(True)

    def test_terminate_reaps_active_transfers_without_publishing(self):
        self.running_interrupt(False)

    def wait_message(self, p, token):
        buf = b""
        deadline = time.monotonic() + 10
        while token not in buf:
            ready, _, _ = select.select([p.stderr], [], [], max(0, deadline - time.monotonic()))
            self.assertTrue(ready, f"fetch did not reach {token!r}")
            part = os.read(p.stderr.fileno(), 4096)
            self.assertTrue(part, buf)
            buf += part

    def assert_stops(self, p):
        try:
            out, err = p.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            self.fail("fetch did not stop its workers after interruption")
        self.assertEqual(p.returncode, 130)
        self.assertEqual(out, b"")
        self.assertIn(b"interrupted", err)

    def test_warm_files_check_cancellation_between_reads(self):
        archive = self.root / "pkg.tar"
        with tarfile.open(archive, "w") as t:
            m = tarfile.TarInfo("source/data")
            data = b"regular file\n" * 100_000
            m.size = len(data)
            t.addfile(m, io.BytesIO(data))

        class Stop:
            def __init__(self):
                self.count = 0

            def check(self):
                self.count += 1
                if self.count == 3:
                    raise KeyboardInterrupt

        for normalized in (False, True):
            with self.subTest(normalized=normalized):
                with self.assertRaises(KeyboardInterrupt):
                    andesite.source_hash(archive, normalized, cancel=Stop())
                self.assertEqual(andesite.source_hash(archive, normalized, cancel=andesite.FetchControl()),
                                 andesite.source_hash(archive, normalized))

    def test_terminate_leaves_another_process_source_lock_alone(self):
        locks = self.build / "work" / ".locks"
        locks.mkdir(parents=True)
        self.curl('raise AssertionError("must not download while cache is locked")\n')
        with (locks / "src.p0.dat").open("a") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            p = self.start(["p0"])
            self.wait_message(p, b"waiting for another download")
            p.terminate()
            self.assert_stops(p)
            self.assertEqual(list((self.build / "sources").iterdir()), [])

    def test_terminate_during_rate_limit_wait(self):
        self.curl('print("429", end="")\nsys.exit(22)\n')
        p = self.start(["p0"])
        self.wait_message(p, b"rate limited (429), waiting a minute")
        p.terminate()
        self.assert_stops(p)
        self.assertEqual(list((self.build / "sources").iterdir()), [])


if __name__ == "__main__":
    unittest.main()
