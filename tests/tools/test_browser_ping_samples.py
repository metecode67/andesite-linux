"""The Browser latency fixture must not discard failed D-Bus pings."""
import runpy
import sys
import types
import unittest
from pathlib import Path
from unittest import mock


TOP = Path(__file__).resolve().parents[2]
FIXTURE = TOP / "src/shell/browser/test-open-file.py"


class BrowserPingSamples(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Load the actual assertion without GI, a D-Bus connection or a browser.
        # Stub imports only; any accidental use of Gio/GLib here fails.
        gi = types.ModuleType("gi")
        repository = types.ModuleType("gi.repository")
        repository.Gio = object()
        repository.GLib = object()
        gi.repository = repository
        with mock.patch.dict(sys.modules, {"gi": gi, "gi.repository": repository}):
            fixture = runpy.run_path(str(FIXTURE))
        cls.check = staticmethod(fixture["assert_responsive"])
        cls.limit = fixture["BLOCK_LIMIT"]

    def check_samples(self, samples, duration=None, alive=False):
        monitor = types.SimpleNamespace(is_alive=lambda: alive)
        self.check(samples, monitor, 10.0, "inert scenario", duration)

    def test_successful_samples(self):
        self.check_samples([(10.0, 0.05, None), (10.25, self.limit / 2, None)])

    def test_mixed_error_and_fast_success_is_not_responsive(self):
        for samples in (
            [(10.0, 0.05, None), (10.25, 8.0, "timeout")],
            [(10.0, 0.02, "transport error"), (10.25, 0.05, None)],
        ):
            with self.subTest(samples=samples), self.assertRaisesRegex(AssertionError, "ping.*failed"):
                self.check_samples(samples)

    def test_only_error_fails(self):
        with self.assertRaisesRegex(AssertionError, "ping.*failed"):
            self.check_samples([(10.0, 0.05, "D-Bus error")])

    def test_empty_window_fails(self):
        with self.assertRaisesRegex(AssertionError, "no D-Bus ping samples"):
            self.check_samples([(9.75, 0.05, None), (11.0, 0.05, None)], duration=1.0)

    def test_latency_limit_remains_strict(self):
        for delay in (self.limit, self.limit + 0.01):
            with self.subTest(delay=delay), self.assertRaisesRegex(AssertionError, "main loop blocked"):
                self.check_samples([(10.0, 0.05, None), (10.25, delay, None)])

    def test_window_keeps_existing_boundaries(self):
        self.check_samples([(9.75, 8.0, "before"), (10.0, 0.05, None),
                            (11.0, 8.0, "at end")], duration=1.0)
        with self.assertRaisesRegex(AssertionError, "ping.*failed"):
            self.check_samples([(10.0, 0.05, None), (11.0, 8.0, "later")])

    def test_monitor_must_have_stopped(self):
        with self.assertRaisesRegex(AssertionError, "monitor did not stop"):
            self.check_samples([(10.0, 0.05, None)], alive=True)


if __name__ == "__main__":
    unittest.main()
