"""Exercise ready-only package preferences using the actual dispatcher and fake workers."""
import contextlib
import io
from pathlib import Path
import runpy
import sys
from types import SimpleNamespace
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


def planner():
    with mock.patch.object(a, "main"):
        return runpy.run_path(str(TOP / "tools/buildall"))


def plan(seq, edges, built=(), extra=()):
    recipes = {n: SimpleNamespace(hash=n, fullversion="1-1", subpackages=[]) for n in [*seq, *extra]}
    return recipes, {}, {}, seq, edges, set(built)


class FakeWorkers:
    """A deterministic clock: no process, mount, package build or host load query."""

    def __init__(self, testcase, data, durations=None, failures=(), load=None):
        self.case = testcase
        self.data = data
        self.edges = data[4]
        self.done = set(data[5])
        self.active = {}
        self.starts = []
        self.now = 0
        self.durations = durations or {}
        self.failures = set(failures)
        self.load = load or (lambda: 0)
        self.seed_runs = []

    def start(self, cmd):
        name = cmd[-2] if cmd[-1] == "--check" else cmd[-1]
        self.case.assertFalse(self.edges[name] - self.done, f"started {name} too early")
        self.case.assertNotIn(name, self.active)
        self.starts.append((name, self.now, len(self.active)))
        self.active[name] = self.now + self.durations.get(name, 1)

        def poll():
            if self.now < self.active[name]:
                return None
            del self.active[name]
            if name in self.failures:
                return 1
            self.done.add(name)
            return 0

        return SimpleNamespace(poll=poll)

    def wait(self, *_):
        self.now = min(self.active.values())

    def sleep(self, secs):
        self.now += secs

    def seed(self, cmd):
        self.seed_runs.append(cmd[-2] if cmd[-1] == "--check" else cmd[-1])
        return SimpleNamespace(returncode=0)

    def run(self, argv=(), seeded=(), log=None):
        main = planner()["main"]
        clock = SimpleNamespace(monotonic=lambda: self.now, sleep=self.sleep)
        workers = SimpleNamespace(Popen=self.start, run=self.seed)
        with mock.patch.dict(main.__globals__, survey=lambda _, **kw: self.data, time=clock,
                             subprocess=workers, changed=lambda *_: False), \
                mock.patch.object(sys, "argv", ["buildall", *argv]), \
                mock.patch.object(a, "make_dirs"), mock.patch.object(a, "say", side_effect=log), \
                mock.patch.object(a, "seed_built", return_value=seeded), \
                mock.patch("os.getloadavg", lambda: (self.load(), 0, 0)), \
                mock.patch("os.waitid", self.wait), contextlib.redirect_stdout(io.StringIO()) as out, \
                contextlib.redirect_stderr(io.StringIO()):
            rc = main()
        return rc, out.getvalue()

    @property
    def order(self):
        return [n for n, _, _ in self.starts]


class BuildPreference(unittest.TestCase):
    def test_default_order_and_ready_only_preference(self):
        edges = {"a": set(), "lib": set(), "other": set(), "heavy": {"lib"}}
        data = plan(list(edges), edges)
        old = FakeWorkers(self, data)
        self.assertEqual(old.run(["-p", "1"])[0], 0)
        self.assertEqual(old.order, ["a", "lib", "other", "heavy"])
        preferred = FakeWorkers(self, data)
        self.assertEqual(preferred.run(["-p", "1", "--prefer", "heavy"])[0], 0)
        self.assertEqual(preferred.order, ["a", "lib", "heavy", "other"])
        multi = FakeWorkers(self, data)
        self.assertEqual(multi.run(["-p", "1", "--prefer", "lib", "--prefer", "heavy"])[0], 0)
        self.assertEqual(multi.order, ["lib", "heavy", "a", "other"])

    def test_named_closure_cache_and_dry_plan_unchanged(self):
        edges = {"lib": set(), "app": {"lib"}}
        data = plan(list(edges), edges, built={"lib"}, extra={"unrelated"})
        old = FakeWorkers(self, data)
        desired = old.run(["--dry-run", "app"])
        for name in ("lib", "app", "unrelated"):
            with self.subTest(name=name):
                preferred = FakeWorkers(self, data)
                self.assertEqual(preferred.run(["--dry-run", "--prefer", name, "app"]), desired)
                self.assertEqual(preferred.starts, [])
                self.assertEqual(preferred.run(["--prefer", name, "app"])[0], 0)
                self.assertEqual(preferred.order, ["app"])

    def test_unknown_or_duplicate_preference_is_explicit_error(self):
        data = plan(["a"], {"a": set()})
        for argv in (["--prefer", "missing"], ["--prefer", "packages/a"], ["--prefer", "A"],
                     ["--prefer", "a", "--prefer", "a"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit) as error:
                FakeWorkers(self, data).run(argv)
            self.assertEqual(error.exception.code, 2)

    def test_runtime_cycle_cut_and_hard_cycle_unaffected(self):
        with mock.patch.object(a, "warn"):
            p = planner()
            seq, edges = p["order"]({"a": (set(), {"b"}), "b": (set(), {"a"})}, [])
        self.assertEqual(seq, ["a", "b"])
        worker = FakeWorkers(self, plan(seq, edges))
        self.assertEqual(worker.run(["--prefer", "b"])[0], 0)
        self.assertEqual(worker.order, ["a", "b"])
        with self.assertRaises(a.Error):
            p["order"]({"a": ({"b"}, set()), "b": ({"a"}, set())}, [])

    def test_load_limit_parallel_capacity_and_worker_failure(self):
        edges = {"lib": set(), "app": {"lib"}, "other": set(), "heavy": set()}
        data = plan(list(edges), edges)
        # Prefer heavy and app, but app is blocked. High host load with one
        # worker must prevent the second launch until fake time advances.
        worker = FakeWorkers(self, data, durations={"heavy": 3, "lib": 2}, failures={"lib"})
        worker.load = lambda: 10 if worker.active and worker.now < 1 else 0
        rc, output = worker.run(["-p", "2", "-l", "1", "--prefer", "heavy", "--prefer", "app"])
        self.assertEqual(rc, 1)
        self.assertEqual(worker.starts[0], ("heavy", 0, 0))
        self.assertGreaterEqual(worker.starts[1][1], 1)
        self.assertTrue(all(count < 2 for _, _, count in worker.starts))
        self.assertNotIn("app", worker.order)
        self.assertIn("skipped app: needs lib", output)

    def test_preference_cannot_launch_after_deadline(self):
        data = plan(["a", "heavy"], {"a": set(), "heavy": set()})
        worker = FakeWorkers(self, data)
        self.assertEqual(worker.run(["--time-limit", "0", "--prefer", "heavy"])[0], 3)
        self.assertEqual(worker.order, [])
        worker = FakeWorkers(self, data)

        def slow_log(message):
            if "building heavy" in message:
                worker.now = 60

        self.assertEqual(worker.run(["--time-limit", "1", "--prefer", "heavy"], log=slow_log)[0], 3)
        self.assertEqual(worker.order, [])
        worker = FakeWorkers(self, data, durations={"heavy": 61})
        self.assertEqual(worker.run(["-p", "1", "--time-limit", "1", "--prefer", "heavy"])[0], 3)
        self.assertEqual(worker.order, ["heavy"])
        self.assertEqual(worker.done, {"heavy"})

    def test_seeded_rebuild_order_unchanged(self):
        data = plan(["a", "b"], {"a": set(), "b": set()}, built={"a", "b"})
        worker = FakeWorkers(self, data)
        self.assertEqual(worker.run(["--self-host", "--prefer", "b"], seeded=["a", "b"])[0], 0)
        self.assertEqual(worker.order, [])
        self.assertEqual(worker.seed_runs, ["a", "b"])


if __name__ == "__main__":
    unittest.main()
