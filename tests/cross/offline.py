"""Compare offline service validation and two Software binaries. Never starts init."""
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import tempfile
from time import perf_counter_ns

image, before, after = [Path(arg).resolve() for arg in sys.argv[1:]]
lib = image / "usr/lib"
loader = [lib / "ld-musl-x86_64.so.1", "--library-path", lib]


def compare(first, second):
    samples = [[], []]
    for i in range(32):
        for j in (i % 2, 1 - i % 2):
            start = perf_counter_ns()
            output = subprocess.run([*loader, *(first, second)[j]], stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT)
            elapsed = (perf_counter_ns() - start) / 1e6
            if output.returncode:
                raise SystemExit(output.stdout.decode())
            if i >= 2:
                samples[j].append(elapsed)
    print("before, after (ms)", *(round(median(row), 3) for row in samples))


with tempfile.TemporaryDirectory() as temp:
    checks = []
    for label in ("before", "after"):
        stage = Path(temp) / label
        stage.mkdir()
        for path in (lib / "dinit.d").iterdir():
            if path.is_file():
                # Point the offline check at the extracted ISO's commands and service lists.
                text = re.sub(r"(?<!\S)/(usr|etc)/", str(image) + r"/\1/", path.read_text())
                (stage / path.name).write_text(text)
        checks.append([image / "usr/bin/dinit-check", "-d", stage, "boot"])
    print("Identical services with compatibility absent")
    compare(*checks)
    print("Software --help")
    compare([before, "--help"], [after, "--help"])
