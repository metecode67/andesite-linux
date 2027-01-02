"""Drive desktop-status with a fake wpctl: frames and clicks must not wait for it."""
import json
import os
from pathlib import Path
import select
import shutil
import signal
import subprocess
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
STATUS = TOP / "packages/desktop-tiling/src/status.c"


class RunningStatus:
    def __init__(self, binary, env):
        self.p = subprocess.Popen([str(binary)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, bufsize=0, text=False, env=env,
                                  start_new_session=True)
        self.raw = b""
        self.header = False
        self.header_open = False
        self.frames = []
        self.eof = False

    def close(self):
        if self.p.poll() is None:
            try:
                os.killpg(self.p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        try:
            self.p.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        for stream in (self.p.stdin, self.p.stdout, self.p.stderr):
            if stream:
                stream.close()

    def _line(self, line):
        if not self.header:
            self.header = line.startswith(b"{")
            return
        if not self.header_open:
            if line == b"[":
                self.header_open = True
            return
        if line.startswith(b"[") and line.endswith(b"],"):
            self.frames.append(json.loads(line[:-1]))

    def pump(self, timeout):
        if self.eof:
            return False
        ready, _, _ = select.select([self.p.stdout], [], [], max(0, timeout))
        if not ready:
            return False
        data = os.read(self.p.stdout.fileno(), 65536)
        if not data:
            self.eof = True
            return False
        self.raw += data
        while b"\n" in self.raw:
            line, self.raw = self.raw.split(b"\n", 1)
            self._line(line)
        return True

    def wait_frame(self, predicate=lambda frame: True, timeout=2.0, after=0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for frame in self.frames[after:]:
                if predicate(frame):
                    return frame
            if self.pump(min(0.05, max(0, end - time.monotonic()))):
                continue
            if self.eof:
                break
        raise AssertionError(f"no matching status frame within {timeout}s; frames={self.frames!r}")

    def write_click(self, name, button):
        self.p.stdin.write(json.dumps({"name": name, "button": button}).encode() + b"\n")
        self.p.stdin.flush()


def blocks(frame, name):
    return [block for block in frame if block.get("name") == name]


class TilingStatus(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not shutil.which("cc"):
            raise unittest.SkipTest("needs cc")
        cls.tmp = tempfile.TemporaryDirectory(prefix="tiling-status-build.")
        root = Path(cls.tmp.name)
        common = ["cc", "-O2", "-Wall", "-Wextra", "-Werror"]
        # Also build with the production defaults so the test flags cannot hide a warning.
        subprocess.run(common + [str(STATUS), "-o", str(root / "status-default")], check=True, timeout=30)
        cls.binary = root / "status"
        subprocess.run(common + ["-DVOLUME_TIMEOUT_MS=250", "-DREDRAW_MAX_SECONDS=1",
                                 str(STATUS), "-o", str(cls.binary)], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="tiling-status.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.calls = self.root / "calls"
        self.state = self.root / "state"
        self.state.write_text("0.40\n")
        self.pidfile = self.root / "wpctl.pid"
        self.clicks = self.root / "clicks"
        self.stub("wpctl", r'''#!/bin/sh
printf '%s\n' "$*" >>"$CALLS"
echo $$ >"$PIDFILE"
if [ "${WPCTL_DELAY:-0}" != 0 ]; then sleep "$WPCTL_DELAY"; fi
case $(cat "$STATE") in
muted) printf 'Volume: 0.25 [MUTED]\n' ;;
*) printf 'Volume: %s\n' "$(cat "$STATE")" ;;
esac
''')
        self.stub("desktop-volume", 'printf "%s\\n" "$*" >>"$CLICKLOG"\n')
        self.env = dict(os.environ, PATH=f"{self.bin}:/usr/bin:/bin", CALLS=str(self.calls),
                        STATE=str(self.state), PIDFILE=str(self.pidfile), CLICKLOG=str(self.clicks),
                        WPCTL_DELAY="0")

    def stub(self, name, body):
        path = self.bin / name
        path.write_text(body)
        path.chmod(0o755)

    def start(self, delay="0"):
        status = RunningStatus(self.binary, dict(self.env, WPCTL_DELAY=delay))
        self.addCleanup(status.close)
        return status

    def calls_now(self):
        return self.calls.read_text().splitlines() if self.calls.exists() else []

    def wait_for(self, condition, timeout=1.5, message="condition"):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if condition():
                return
            time.sleep(0.01)
        self.fail(f"timed out waiting for {message}")

    def test_slow_query_does_not_block_first_frame_clicks_or_timeout(self):
        status = self.start(delay="5")
        began = time.monotonic()
        frame = status.wait_frame(timeout=0.8)
        self.assertLess(time.monotonic() - began, 0.8)
        self.assertTrue(status.header and status.header_open, "i3bar header was not emitted")
        self.assertIn("cpu", {block["name"] for block in frame})
        self.assertEqual(blocks(frame, "volume"), [], "volume appears before the query answered")

        self.wait_for(lambda: self.pidfile.exists() and self.calls_now(), message="slow wpctl to start")
        slow_pid = int(self.pidfile.read_text())
        after = len(status.frames)
        status.write_click("volume", 4)
        self.wait_for(lambda: self.clicks.exists() and self.clicks.read_text().strip() == "up",
                      timeout=0.5, message="click while wpctl is stuck")
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"])

        # The hung query is bounded, killed and not retried without a request.
        # Wait for the frame drawn after the timeout instead of a fixed sleep:
        # that proves the status process kept serving requests without retrying.
        self.wait_for(lambda: not Path(f"/proc/{slow_pid}").exists(), timeout=1.0,
                      message="hung wpctl to be killed")
        frame = status.wait_frame(timeout=1.5, after=after)
        self.assertIn("clock", {block["name"] for block in frame})
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"])

    def test_volume_arrives_asynchronously_and_refreshes_only_on_signal(self):
        status = self.start()
        frame = status.wait_frame(timeout=0.8)
        self.assertNotIn("volume", {block["name"] for block in frame})

        def has_volume(text, frame):
            volume = blocks(frame, "volume")
            return len(volume) == 1 and text in volume[0]["full_text"]

        status.wait_frame(lambda frame: has_volume("40%", frame), timeout=1.0)
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"])

        self.state.write_text("0.70\n")
        after = len(status.frames)
        status.p.send_signal(signal.SIGUSR1)
        status.wait_frame(lambda frame: has_volume("70%", frame), timeout=1.0, after=after)
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"] * 2)

        self.state.write_text("muted\n")
        after = len(status.frames)
        status.p.send_signal(signal.SIGUSR1)
        status.wait_frame(lambda frame: has_volume("muted", frame), timeout=1.0, after=after)
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"] * 3)

        # Clock redraws happen every second in this test build, but wpctl is not spawned again.
        # Observe the new frame so a missing redraw or an exited status cannot pass.
        after = len(status.frames)
        frame = status.wait_frame(lambda block_frame: blocks(block_frame, "clock"), timeout=1.5, after=after)
        self.assertEqual(len(blocks(frame, "clock")), 1)
        self.assertEqual(self.calls_now(), ["get-volume @DEFAULT_AUDIO_SINK@"] * 3)


if __name__ == "__main__":
    unittest.main()
