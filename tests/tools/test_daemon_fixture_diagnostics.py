"""Exercise failure-only daemon fixture diagnostics without a bus or root."""
from pathlib import Path
import os
import sys
import tempfile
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

    def failure_note(self):
        original = RuntimeError("fixture timeout")
        with mock.patch.object(diag.time, "monotonic", side_effect=[10.0, 70.125]):
            with self.assertRaises(RuntimeError) as raised:
                with diag.creation_diagnostics(self.root, "demo"):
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
        with mock.patch.object(diag, "_creation_progress", side_effect=AssertionError("unexpected read")):
            with diag.creation_diagnostics(self.root, "demo"):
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


if __name__ == "__main__":
    unittest.main()
