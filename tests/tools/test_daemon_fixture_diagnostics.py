"""Exercise failure-only daemon fixture diagnostics without a bus or root."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "daemon"))
import fixture_diagnostics as diag  # noqa: E402


class DaemonFixtureDiagnostics(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "etc").mkdir()
        (self.root / "home").mkdir()
        self.passwd = self.root / "etc/passwd"
        self.passwd.write_text("root:fixture-value:0:0:Fixture:/root:/bin/sh\n")

    def failure_note(self, markers=None):
        original = RuntimeError("fixture timeout")
        with mock.patch.object(diag.time, "monotonic", side_effect=[10.0, 70.125]):
            with self.assertRaises(RuntimeError) as raised:
                with diag.creation_diagnostics(self.root, "demo", markers):
                    raise original
        self.assertIs(raised.exception, original)
        self.assertEqual(str(raised.exception), "fixture timeout")
        self.assertEqual(len(getattr(original, "__notes__", [])), 1)
        return original.__notes__[0]

    def test_failure_preserves_original_and_reports_only_progress(self):
        self.assertEqual(self.failure_note(),
                         "CreateUser fixture after 60.125s: passwd-row=no, home-dir=no, shadow-lock=no")
        self.passwd.write_text("demo:fixture-value:1000:1000:Fixture:/home/demo:/bin/sh\n")
        (self.root / "home/demo").mkdir()
        (self.root / "etc/shadow.lock").write_text("fixture-lock-owner")
        # Neither record text nor the lock's contents should appear in a note.
        self.assertEqual(self.failure_note(),
                         "CreateUser fixture after 60.125s: passwd-row=yes, home-dir=yes, shadow-lock=yes")

    def test_success_reads_no_fixture_records(self):
        with (mock.patch.object(diag, "_creation_progress", side_effect=AssertionError("unexpected read")),
              mock.patch.object(diag, "_stage_progress", side_effect=AssertionError("unexpected read"))):
            with diag.creation_diagnostics(self.root, "demo", self.root / "markers"):
                pass

    def test_unavailable_and_nonregular_records_do_not_hide_failure(self):
        self.passwd.unlink()
        expected = "CreateUser fixture after 60.125s: passwd-row=unavailable, home-dir=no, shadow-lock=no"
        self.assertEqual(self.failure_note(), expected)
        # A generated symlink target and FIFO never become account data.
        other = self.root / "fixture-file"
        other.write_text("demo:fixture-value\n")
        self.passwd.symlink_to(other)
        self.assertEqual(self.failure_note(), expected)
        self.passwd.unlink()
        os.mkfifo(self.passwd)
        self.assertEqual(self.failure_note(), expected)

    def test_diagnostic_error_does_not_replace_original_failure(self):
        with mock.patch.object(diag, "_creation_progress", side_effect=OSError("fixture detail")):
            self.assertEqual(self.failure_note(),
                             "CreateUser fixture after 60.125s: fixture progress unavailable")

    def test_failure_stage_states_and_no_secret_values(self):
        markers = self.root / "markers"
        markers.mkdir()
        shadow = self.root / "etc/shadow"
        field = "$6$rounds=50000$" + "S" * 16 + "$" + "T" * 86
        for data, state in (
            ("other:!:20000:0:99999:7:::\n", "no-row"),
            ("demo:!:20000:0:99999:7:::\n", "locked"),
            ("demo::20000:0:99999:7:::\n", "empty"),
            ("demo:" + field + ":20000:0:99999:7:::\n", "expected-format"),
            ("demo:fixture-secret:20000:0:99999:7:::\n", "other"),
            ("demo:malformed\n", "unavailable"),
            ("demo:!:20000:0:99999:7:::\ndemo:!:20000:0:99999:7:::\n", "unavailable"),
        ):
            with self.subTest(state=state):
                shadow.write_text(data)
                self.assertEqual(diag._stage_progress(self.root, "demo", markers),
                                 f"helper-started=no, helper-returned=no, shadow-field={state}")
        shadow.write_text("demo:" + field + ":20000:0:99999:7:::\n")
        (markers / "started").mkdir()
        (markers / "returned-ok").mkdir()
        note = self.failure_note(markers)
        self.assertTrue(note.endswith("helper-started=yes, helper-returned=ok, shadow-field=expected-format"))
        self.assertNotIn(field, note)
        self.assertNotIn(str(self.root), note)
        (markers / "returned-ok").rmdir()
        (markers / "returned-failed").mkdir()
        self.assertIn("helper-returned=failed", self.failure_note(markers))
        (markers / "returned-ok").mkdir()
        self.assertIn("helper-returned=unavailable", self.failure_note(markers))

    def test_stage_nonregular_oversized_and_invalid_marker_records(self):
        markers = self.root / "markers"
        markers.mkdir()
        shadow = self.root / "etc/shadow"
        started, returned = markers / "started", markers / "returned-ok"
        self.assertEqual(diag._stage_progress(self.root, "demo", markers),
                         "helper-started=no, helper-returned=no, shadow-field=unavailable")
        other = self.root / "synthetic"
        other.write_text("demo:fixture-secret:20000:0:99999:7:::\n")
        shadow.symlink_to(other)
        started.symlink_to(other)
        os.mkfifo(returned)
        expected = "helper-started=unavailable, helper-returned=unavailable, shadow-field=unavailable"
        self.assertEqual(diag._stage_progress(self.root, "demo", markers), expected)
        shadow.unlink()
        os.mkfifo(shadow)
        self.assertEqual(diag._stage_progress(self.root, "demo", markers), expected)
        shadow.unlink()
        shadow.write_bytes(b"x" * (1 << 20))
        started.unlink()
        started.write_text("fixture-secret\n")
        returned.unlink()
        returned.write_text("fixture-secret\n")
        self.assertEqual(diag._stage_progress(self.root, "demo", markers), expected)
        self.assertNotIn("fixture-secret", self.failure_note(markers))
        markers.rename(self.root / "markers-real")
        markers.symlink_to(self.root / "markers-real", target_is_directory=True)
        self.assertEqual(diag._stage_progress(self.root, "demo", markers), expected)

    def test_additional_diagnostics_do_not_mask_original(self):
        with mock.patch.object(diag, "_stage_progress", side_effect=OSError("fixture detail")):
            self.assertTrue(self.failure_note(self.root / "markers").endswith(
                "passwd-row=no, home-dir=no, shadow-lock=no, stage progress unavailable"))


class CreationWrapper(unittest.TestCase):
    def setUp(self):
        # Only an inert synthetic executable receives these arguments.
        tmp = tempfile.TemporaryDirectory(prefix="andesited-test. ' ")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        self.root = self.top / "root"
        self.root.mkdir()
        self.markers = self.top / "creation markers"
        bindir = self.top / "bin"
        bindir.mkdir()
        self.helper = bindir / "fixture-helper"
        self.real = self.top / "inert ' helper"
        self.real.write_text("""#!/bin/sh
printf '%s\\n' "$@"
IFS= read -r input
printf '%s\\n' "$input"
printf 'synthetic stderr\\n' >&2
[ "$5" != fail ] || exit 9
""")
        self.real.chmod(0o700)
        self.helper.symlink_to(self.real)
        diag.wrap_creation_helper(self.helper, self.root, self.markers)
        self.args = ["-P", str(self.root), "-m", "-c", "Demo ' person", "-G", "synthetic", "--", "demo"]

    def run_helper(self, args):
        return subprocess.run([self.helper, *args], input="synthetic input\n", text=True,
                              capture_output=True, timeout=3)

    def test_guard_rejects_wrong_prefix_shape_and_extra_arguments(self):
        for args in ([], self.args[:1] + [str(self.top / "elsewhere")] + self.args[2:],
                     self.args + ["extra"], self.args[:2] + ["-R"] + self.args[3:],
                     self.args[:7] + ["-P"] + self.args[8:]):
            with self.subTest(args=args):
                result = self.run_helper(args)
                self.assertEqual((result.returncode, result.stdout, result.stderr), (125, "", ""))
                self.assertEqual(list(self.markers.iterdir()), [])

    def test_wrapper_preserves_arguments_streams_and_exit_status(self):
        for value, status, state in (("Demo ' person", 0, "returned-ok"), ("fail", 9, "returned-failed")):
            with self.subTest(status=status):
                for marker in self.markers.iterdir():
                    marker.rmdir()
                args = self.args.copy()
                args[4] = value
                expected = subprocess.run([self.real, *args], input="synthetic input\n", text=True,
                                          capture_output=True, timeout=3)
                result = self.run_helper(args)
                self.assertEqual(result.returncode, status)
                self.assertEqual((result.returncode, result.stdout, result.stderr),
                                 (expected.returncode, expected.stdout, expected.stderr))
                self.assertTrue((self.markers / "started").is_dir())
                self.assertTrue((self.markers / state).is_dir())
                self.assertEqual(self.markers.stat().st_mode & 0o777, 0o700)

    def test_inflight_marker_and_best_effort_write_failures(self):
        with subprocess.Popen([self.helper, *self.args], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as proc:
            try:
                deadline = time.monotonic() + 2
                while not (self.markers / "started").exists() and time.monotonic() < deadline:
                    time.sleep(.005)
                self.assertTrue((self.markers / "started").is_dir())
                self.assertFalse((self.markers / "returned-ok").exists())
                self.assertFalse((self.markers / "returned-failed").exists())
                self.assertIsNone(proc.poll())
            finally:
                proc.communicate("synthetic input\n", timeout=3)
            self.assertEqual(proc.returncode, 0)
        for marker in self.markers.iterdir():
            marker.rmdir()
        sentinel = self.top / "untouched"
        sentinel.write_text("untouched")
        (self.markers / "started").symlink_to(sentinel)
        os.mkfifo(self.markers / "returned-ok")
        result = self.run_helper(self.args)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr, "synthetic stderr\n")
        self.assertEqual(sentinel.read_text(), "untouched")



if __name__ == "__main__":
    unittest.main()
