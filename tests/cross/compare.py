"""Compare launch paths on a verified, extracted Debian sample and Andesite ISO."""
import os
from pathlib import Path
import shutil
from statistics import median
import subprocess
import sys
import tempfile
import time

iso, tree = map(Path.resolve, map(Path, sys.argv[1:]))
musl = iso / "usr/lib"
native = [musl / "ld-musl-x86_64.so.1", "--library-path", musl, iso / "usr/bin/env"]
lib = tree / "usr/lib/x86_64-linux-gnu"
loader = "ld-linux-x86-64.so.2"
apps = ("git", "htop", "jq")
env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C"}


def measure(command):
    times = []
    for _ in range(21):
        start = time.perf_counter_ns()
        subprocess.run(command, env=env, stdout=subprocess.DEVNULL, check=True)
        times.append((time.perf_counter_ns() - start) / 1e6)
    return round(median(times[1:]), 3)


def bench(label, directory, paths, variables=()):
    prefix = [*native, *variables, directory / loader, "--inhibit-cache",
              "--library-path", directory]
    files = set()
    for app, path in zip(apps, paths):
        listing = subprocess.check_output([*prefix, "--list", path], env=env, text=True)
        files.add(path.resolve())
        for line in listing.splitlines():
            if "linux-vdso" in line:
                continue
            resolved = Path(line.split(" => ")[-1].split(" (")[0].strip()).resolve()
            if not resolved.is_relative_to(directory):
                raise ValueError(f"unexpected library {line}")
            files.add(resolved)
        print(label, app, measure([*prefix, path, "--version"]), "ms")
    print(label, sum(f.stat().st_size for f in files), "unique executable + DSO bytes")


with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    binaries = [tree / "usr/bin" / name for name in apps]
    bench("local", lib, binaries)
    shared = work / "shared"
    shared.mkdir()
    for path in [*binaries, *lib.glob("*.so*")]:
        if path.is_file():
            shutil.copy2(path, shared / path.name, follow_symlinks=False)
    bench("flat", shared, [shared / name for name in apps])
    for name, path in zip(apps, binaries):
        (work / name).symlink_to(path)
    bench("mixed", lib, [work / name for name in apps],
          [f"XDG_DATA_DIRS={tree}/usr/share:/usr/share", f"PATH={tree}/usr/bin:/usr/bin"])
