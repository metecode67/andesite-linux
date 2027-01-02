#!/usr/bin/env python3
"""tools/fetch --hash must download packages in parallel and print in argument order."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]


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


if __name__ == "__main__":
    unittest.main()
