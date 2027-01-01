"""Exercise the greeter primary-client wrapper and its status handoff."""
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
WRAPPER = TOP / "src/shell/greeter/greeter-session-run"


class GreeterStatus(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-greeter-status.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.status = self.root / "status"
        self.calls = self.root / "calls"
        self.marker = self.root / "marker"
        self.stub("andesite-session", r'''#!/bin/sh
printf '%s\n' "$*" >"$CALLS"
{
    printf 'started %s\n' "$$"
    trap 'echo TERM >>"$MARKER"; exit 143' TERM
    trap 'echo INT >>"$MARKER"; exit 130' INT
    trap 'echo HUP >>"$MARKER"; exit 129' HUP
    if [ "${HOLD-}" = 1 ]; then
        : >"$MARKER.ready"
        while :; do command sleep 0.05; done
    fi
    IFS= read -r line
    printf '%s\n' "$line" >"$INPUT"
    exit "${PROGRAM_STATUS:-0}"
} >>"$MARKER"
''')
        self.env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}",
                        ANDESITE_GREETER_STATUS_FILE=str(self.status),
                        CALLS=str(self.calls), MARKER=str(self.marker),
                        INPUT=str(self.root / "stdin"))

    def stub(self, name, script):
        path = self.bin / name
        path.write_text(script)
        path.chmod(0o755)

    def invoke(self, *args, **env):
        return subprocess.run(["sh", str(WRAPPER), *args], env=dict(self.env, **env),
                              input="typed input\n", capture_output=True, text=True, timeout=5)

    def test_success_and_failure_status_and_args(self):
        result = self.invoke("greeter", "/usr/bin/andesite-greeter")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.status.read_text(), "0\n")
        self.assertEqual(self.calls.read_text(), "greeter greeter /usr/bin/andesite-greeter\n")
        self.assertEqual((self.root / "stdin").read_text(), "typed input\n")

        result = self.invoke("setup", "/usr/bin/andesite-setup", PROGRAM_STATUS="7")
        self.assertEqual(result.returncode, 7, result.stderr)
        self.assertEqual(self.status.read_text(), "7\n")
        self.assertEqual(self.calls.read_text(), "greeter setup /usr/bin/andesite-setup\n")

    def test_status_write_failure_is_an_error(self):
        missing = self.root / "missing/status"
        result = subprocess.run(["sh", str(WRAPPER), "greeter"], env=dict(
            self.env, ANDESITE_GREETER_STATUS_FILE=str(missing), PROGRAM_STATUS="0"),
            input="", capture_output=True, text=True, timeout=5)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(missing.exists())

    def test_closed_stdin_does_not_abort_the_wrapper(self):
        result = subprocess.run(["sh", "-c", 'exec 0<&-; exec sh "$1" greeter', "sh", str(WRAPPER)],
                                env=self.env, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.status.read_text(), "0\n")

    def test_signals_are_forwarded_and_status_is_recorded(self):
        ready = self.root / "marker.ready"
        for sig, expected, name in ((signal.SIGTERM, 143, "TERM"),
                                    (signal.SIGINT, 130, "INT"),
                                    (signal.SIGHUP, 129, "HUP")):
            with self.subTest(signal=name):
                self.status.unlink(missing_ok=True)
                ready.unlink(missing_ok=True)
                self.marker.unlink(missing_ok=True)
                proc = subprocess.Popen(["sh", str(WRAPPER), "setup", "/usr/bin/andesite-setup"],
                                        env=dict(self.env, HOLD="1"), stdin=subprocess.PIPE,
                                        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
                try:
                    deadline = time.monotonic() + 5
                    while not ready.exists():
                        self.assertIsNone(proc.poll(), "wrapper ended before the child started")
                        if time.monotonic() >= deadline:
                            self.fail("child did not start")
                        time.sleep(0.02)
                    proc.send_signal(sig)
                    _, err = proc.communicate(timeout=5)
                    self.assertEqual(proc.returncode, expected, err)
                    self.assertEqual(self.status.read_text(), f"{expected}\n")
                    self.assertIn(f"{name}\n", self.marker.read_text())
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait()


if __name__ == "__main__":
    unittest.main()
