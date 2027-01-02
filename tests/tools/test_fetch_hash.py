#!/usr/bin/env python3
"""tools/fetch --hash must download packages in parallel and print in argument order."""
import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite  # noqa: E402


class HashParallel(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-fetch-hash.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.started = self.root / "started"
        self.done = self.root / "done"
        self.started.mkdir()
        self.done.mkdir()
        self.failed_once = self.root / "failed_once"
        self.payloads = {
            "p1": b"first package payload\n",
            "p2": b"second package payload\n",
        }
        for name, data in self.payloads.items():
            (self.root / f"{name}.payload").write_bytes(data)

        bindir = self.root / "bin"
        bindir.mkdir()
        curl = bindir / "curl"
        curl.write_text(f"""#!/usr/bin/env python3
import pathlib, sys, time
root = pathlib.Path({str(self.root)!r})
url = sys.argv[-1]
name = "p1" if "/p1." in url else "p2"
started = root / "started"
done = root / "done"
(started / name).touch()
def wait(condition, seconds):
    end = time.monotonic() + seconds
    while not condition():
        if time.monotonic() >= end:
            return False
        time.sleep(0.01)
    return True
if (root / "failed_once").exists():
    sys.exit(22)
if not wait(lambda: all((started / n).exists() for n in ("p1", "p2")), 5.0):
    (root / "failed_once").touch()
    print("downloads did not start together", file=sys.stderr)
    sys.exit(1)
out = pathlib.Path(sys.argv[sys.argv.index("-o") + 1])
if name == "p2":
    out.write_bytes((root / "p2.payload").read_bytes())
    (done / "p2").touch()
else:
    # p1 finishes after p2 so worker completion order differs from argument order.
    if not wait(lambda: (done / "p2").exists(), 2.0):
        sys.exit(1)
    out.write_bytes((root / "p1.payload").read_bytes())
print("200", end="")
""")
        curl.chmod(0o755)

        packages = self.root / "packages"
        for name in ("p1", "p2"):
            recipe = packages / name / "recipe.sh"
            recipe.parent.mkdir(parents=True)
            recipe.write_text(
                f'name={name}\nversion=1\nrelease=1\nsummary=test\n'
                f'url=https://example.invalid/\nlicense=MIT\n'
                f'sources=("https://example.invalid/{name}.tar.gz")\n'
                f'sha256=("{"0" * 64}")\n')
        self.env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}",
                        ANDESITE_BUILD=str(self.root / "build"),
                        ANDESITE_PACKAGES=str(packages))
        self.env.pop("ANDESITE_SOURCE_MIRROR", None)

    def test_hash_prints_in_argument_order_and_downloads_in_parallel(self):
        run = subprocess.run([TOP / "tools/fetch", "--hash", "p1", "p2"], env=self.env,
                             capture_output=True, text=True, timeout=12)
        self.assertEqual(run.returncode, 0, run.stderr)
        expected = "".join(
            f'sha256=("{hashlib.sha256(self.payloads[name]).hexdigest()}")\n'
            for name in ("p1", "p2"))
        self.assertEqual(run.stdout, expected)
        self.assertTrue((self.started / "p1").exists())
        self.assertTrue((self.started / "p2").exists())


class RecipeSourcesParallel(unittest.TestCase):
    """A single recipe's URL sources must start together, not wait in source order."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-fetch-sources.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.started = self.root / "started"
        self.done = self.root / "done"
        self.started.mkdir()
        self.done.mkdir()
        self.payloads = {
            "m1": b"first source of one recipe\n",
            "m2": b"second source of one recipe\n",
        }
        for name, data in self.payloads.items():
            (self.root / f"{name}.payload").write_bytes(data)

        bindir = self.root / "bin"
        bindir.mkdir()
        curl = bindir / "curl"
        curl.write_text(f"""#!/usr/bin/env python3
import pathlib, sys, time
root = pathlib.Path({str(self.root)!r})
url = sys.argv[-1]
name = "m1" if "/m1." in url else "m2"
started = root / "started"
done = root / "done"
(started / name).touch()
def wait(condition, seconds):
    end = time.monotonic() + seconds
    while not condition():
        if time.monotonic() >= end:
            return False
        time.sleep(0.01)
    return True
if not wait(lambda: all((started / n).exists() for n in ("m1", "m2")), 5.0):
    print("sources of one recipe did not start together", file=sys.stderr)
    sys.exit(1)
out = pathlib.Path(sys.argv[sys.argv.index("-o") + 1])
if name == "m2":
    out.write_bytes((root / "m2.payload").read_bytes())
    (done / "m2").touch()
else:
    if not wait(lambda: (done / "m2").exists(), 2.0):
        sys.exit(1)
    out.write_bytes((root / "m1.payload").read_bytes())
print("200", end="")
""")
        curl.chmod(0o755)

        recipe = self.root / "packages" / "multi" / "recipe.sh"
        recipe.parent.mkdir(parents=True)
        recipe.write_text(
            'name=multi\nversion=1\nrelease=1\nsummary=test\n'
            'url=https://example.invalid/\nlicense=MIT\n'
            'sources=("https://example.invalid/m1.tar.gz" "https://example.invalid/m2.tar.gz")\n'
            f'sha256=("{"0" * 64}" "{"0" * 64}")\n')
        self.env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}",
                        ANDESITE_BUILD=str(self.root / "build"),
                        ANDESITE_PACKAGES=str(self.root / "packages"))
        self.env.pop("ANDESITE_SOURCE_MIRROR", None)

    def test_sources_of_one_recipe_download_together_and_print_in_order(self):
        run = subprocess.run([TOP / "tools/fetch", "--hash", "multi"], env=self.env,
                             capture_output=True, text=True, timeout=12)
        self.assertEqual(run.returncode, 0, run.stderr)
        expected = "sha256=(" + "\n        ".join(
            f'"{hashlib.sha256(self.payloads[name]).hexdigest()}"'
            for name in ("m1", "m2")) + ")\n"
        self.assertEqual(run.stdout, expected)
        self.assertTrue((self.started / "m1").exists())
        self.assertTrue((self.started / "m2").exists())


class UnreadableGeneratedArchive(unittest.TestCase):
    """A GitLab archive with no readable tar content must not become a cached hash."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-fetch-unreadable.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.response = self.root / "response"
        self.requests = self.root / "requests"
        bindir = self.root / "bin"
        bindir.mkdir()
        curl = bindir / "curl"
        curl.write_text(f"""#!/usr/bin/env python3
import pathlib, sys
root = pathlib.Path({str(self.root)!r})
with (root / "requests").open("a") as log:
    log.write("request\\n")
out = pathlib.Path(sys.argv[sys.argv.index("-o") + 1])
out.write_bytes((root / "response").read_bytes())
print("200", end="")
""")
        curl.chmod(0o755)
        recipe = self.root / "packages/generated/recipe.sh"
        recipe.parent.mkdir(parents=True)
        recipe.write_text(
            'name=generated\nversion=1\nrelease=1\nsummary=test\n'
            'url=https://example.invalid/\nlicense=MIT\n'
            'sources=("https://gitlab.freedesktop.org/x/x/-/archive/v1/x-v1.tar.gz")\n'
            f'sha256=("{"0" * 64}")\n')
        self.env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}",
                        ANDESITE_BUILD=str(self.root / "build"),
                        ANDESITE_PACKAGES=str(self.root / "packages"))
        self.env.pop("ANDESITE_SOURCE_MIRROR", None)
        self.dest = self.root / "build/sources/x-v1.tar.gz"
        self.mismatch = self.dest.with_name(self.dest.name + ".mismatch")

    def fetch(self):
        return subprocess.run([TOP / "tools/fetch", "--hash", "generated"], env=self.env,
                              capture_output=True, text=True, timeout=12)

    @staticmethod
    def valid_archive():
        buffer = io.BytesIO()
        with tarfile.open(fileobj=buffer, mode="w:gz") as archive:
            data = b"valid archive\n"
            info = tarfile.TarInfo("x-v1/README")
            info.size, info.mode = len(data), 0o644
            archive.addfile(info, io.BytesIO(data))
        return buffer.getvalue()

    def test_remote_unreadable_archive_is_rejected(self):
        corrupt = b"not a tar archive"
        self.response.write_bytes(corrupt)
        run = self.fetch()
        self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertNotIn("content:unreadable", run.stdout + run.stderr)
        self.assertFalse(self.dest.exists())
        self.assertEqual(self.mismatch.read_bytes(), corrupt)
        self.assertEqual(self.requests.read_text().splitlines(), ["request"])
        self.assertFalse(list(self.dest.parent.glob("*.part")))

    def test_cached_unreadable_archive_is_refetched(self):
        corrupt = b"not a tar archive"
        self.dest.parent.mkdir(parents=True)
        self.dest.write_bytes(corrupt)
        archive = self.valid_archive()
        self.response.write_bytes(archive)
        expected = andesite.CONTENT + andesite.content_hash(fileobj=io.BytesIO(archive))
        run = self.fetch()
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(run.stdout, f'sha256=("{expected}")\n')
        self.assertEqual(self.dest.read_bytes(), archive)
        self.assertEqual(self.mismatch.read_bytes(), corrupt)
        self.assertEqual(self.requests.read_text().splitlines(), ["request"])


if __name__ == "__main__":
    unittest.main()
