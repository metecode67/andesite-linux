"""Time launcher preparation without publishing links or touching the source tree."""
import json
import os
from pathlib import Path
import runpy
from statistics import median
import sys
import tempfile
from time import perf_counter_ns


def measure(before, after, current):
    # This comparison varies exports.py only. Both versions use the same launcher.
    sys.path.insert(0, str(after / "src/cross"))
    versions = [runpy.run_path(str(tree / "src/cross/exports.py"))["Exports"] for tree in (before, after)]
    state = json.loads((current / "state.json").read_text())
    print(len(state["packages"]), "packages,", sum(len(p["files"]) for p in state["packages"].values()), "files")
    samples = [[], []]
    for i in range(12):
        for j in (i % 2, 1 - i % 2):
            with tempfile.TemporaryDirectory() as tmp:
                os.environ.update(HOME=tmp, XDG_DATA_HOME=tmp)
                root = Path(tmp) / "files"
                root.symlink_to(current / "files")
                links = versions[j]("debian")
                links.journal = Path(tmp) / "journal"
                start = perf_counter_ns()
                links.prepare(root, {}, state.copy())
                elapsed = (perf_counter_ns() - start) / 1e6
                if i >= 2:
                    samples[j].append(elapsed)
    print("Median before, after (ms)", *(round(median(row), 3) for row in samples))


if __name__ == "__main__":
    measure(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
