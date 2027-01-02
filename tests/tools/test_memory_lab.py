"""Exercise the lab's actual counter readers on ordinary files, without a VM."""

import re
import subprocess
import tempfile
import unittest
from pathlib import Path

DOC = Path(__file__).resolve().parents[2] / "docs/performance-memory-lab.md"
BLOCKS = re.findall(r"^```bash\n(.*?)^```$", DOC.read_text(), re.M | re.S)


def measurement():
    # Exclude all setup, cgroup writes and cleanup. Replace only the allocation
    # worker with a switch to a second directory of synthetic counters.
    lab = BLOCKS[-1]
    start = lab.index('\n', lab.index('echo 1 > "$cg/memory.oom.group"'))
    end = lab.index("# Join the cgroup", start)
    report = lab.index("\nPY\n", end) + 4
    return ("set -euo pipefail\ncg=$1\n" + lab[start:end] +
            "cg=$2\nrc=$3\n" + lab[report:])


class MemoryLab(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.before, self.after = (Path(tmp.name) / name for name in ("before", "after"))
        for root, n in ((self.before, 0), (self.after, 5)):
            root.mkdir()
            for kind, some, full in (("memory", 4, 10), ("io", 1, 3)):
                (root / f"{kind}.pressure").write_text(
                    f"some avg10=0.00 total={120+some*n}\nfull avg10=0.00 total={10+full*n}\n")
            (root / "memory.events").write_text("low 0\nhigh 0\nmax 0\noom 0\noom_kill 0\n")
            (root / "memory.stat").write_text(f"anon 10\npgmajfault {3+n}\n")

    def sample(self, status=0):
        return subprocess.run(["bash", "-c", measurement(), "fixture",
                               self.before, self.after, str(status)],
                              capture_output=True, text=True, timeout=5)

    def invalid_counter(self, root, name, data):
        path = root / name
        saved = path.read_text() if path.exists() else None
        try:
            if data is None:
                path.unlink()
            else:
                path.write_text(data)
            result = self.sample()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("INVALID trial", result.stderr)
            return result
        finally:
            if saved is None:
                path.unlink()
            else:
                path.write_text(saved)

    def test_scripts_parse(self):
        self.assertEqual(len(BLOCKS), 3)
        for block in BLOCKS:
            subprocess.run(["bash", "-n"], input=block, text=True, check=True)
        compile(BLOCKS[-1].split("|| rc=$?\n", 1)[1].split("\nPY\n", 1)[0],
                str(DOC), "exec")

    def test_valid_pair(self):
        (self.after / "memory.swap.peak").write_text("0\n")
        result = self.sample()
        self.assertEqual(result.returncode, 0, result.stderr)
        values = dict(line.split() for line in result.stdout.splitlines())
        self.assertEqual(values["memory.some"], "20")
        self.assertEqual(values["memory.full"], "50")
        self.assertEqual(values["io.full"], "15")
        self.assertEqual(values["io.some"], "5")
        self.assertEqual(values["stat.pgmajfault"], "5")
        self.assertEqual(values["memory.peak"], "unavailable")
        self.assertEqual(values["memory.swap.peak"], "0")

    def test_incomplete_or_invalid_samples(self):
        for root in (self.before, self.after):
            for name, data in (
                ("io.pressure", None),
                ("memory.pressure", "some total=3\n"),
                ("io.pressure", "some total=9 total=10\nfull total=1\n"),
                ("memory.events", "low 0\nhigh 0\nmax 0\noom 0\n"),
                ("memory.stat", "pgmajfault bad\n"),
                ("memory.stat", "pgmajfault 2\npgmajfault 2\n"),
            ):
                with self.subTest(endpoint=root.name, file=name, data=data):
                    result = self.invalid_counter(root, name, data)
                    self.assertNotIn("io.some", result.stdout)

    def test_rejected_trials(self):
        self.assertNotEqual(self.sample(status=124).returncode, 0)
        events = (self.after / "memory.events").read_text()
        for root, name, data in (
            (self.after, "memory.swap.peak", "123\n456\n"),
            (self.after, "memory.stat", "pgmajfault 1\n"),
            (self.after, "memory.peak", "unknown\n"),
            (self.after, "memory.events", events.replace("oom 0", "oom 1")),
            (self.before, "memory.events", events + "new 0\n"),
            (self.after, "memory.events", events + "new 0\n"),
        ):
            with self.subTest(endpoint=root.name, file=name, data=data):
                self.invalid_counter(root, name, data)


if __name__ == "__main__":
    unittest.main()
