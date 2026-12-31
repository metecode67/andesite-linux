"""Drive desktop-power against dummy fuzzel processes in a private session."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


POWER = Path(__file__).resolve().parents[2] / "packages/desktop-tiling/bin/desktop-power"
DISPLAY = "wayland-test"


class DesktopPower(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-power.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.calls = self.root / "calls"
        self.pids = self.root / "pids"
        self.pids.write_text("")
        self.procs = []
        self.addCleanup(self.stop_processes)

        self.stub("pgrep", """
while IFS= read -r pid; do
    [ -r "/proc/$pid/stat" ] || continue
    state=$(awk '{print $3}' "/proc/$pid/stat" 2>/dev/null)
    [ "$state" = Z ] || printf '%s\\n' "$pid"
done <"$PIDS"
""")
        self.stub("fuzzel", 'printf "fuzzel %s\\n" "$*" >>"$CALLS"; printf "0\\n"; exit 0')
        self.stub("desktop-lock", 'printf "desktop-lock\\n" >>"$CALLS"; exit 0')
        self.stub("notify-send", 'printf "notify-send %s\\n" "$*" >>"$CALLS"; exit 0')
        self.env = dict(os.environ, PATH=f"{self.bin}:/usr/bin:/bin",
                        PIDS=str(self.pids), CALLS=str(self.calls))

    def stub(self, name, body):
        path = self.bin / name
        path.write_text("#!/bin/sh\n" + body.strip() + "\n")
        path.chmod(0o755)

    def stop_processes(self):
        for proc in self.procs:
            if proc.poll() is None:
                proc.kill()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            if proc.stdin:
                proc.stdin.close()

    def refresh_pids(self):
        self.pids.write_text("".join(f"{proc.pid}\n" for proc in self.procs if proc.poll() is None))

    def spawn(self, display, *, menu=False, stubborn=False):
        loop = "while :; do read x || sleep 0.1; done"
        if stubborn:
            loop = "trap '' TERM; " + loop
        args = ["/bin/sh", "-c", loop]
        if menu:
            args.append("--namespace=desktop-power")
        env = dict(os.environ, WAYLAND_DISPLAY=display)
        proc = subprocess.Popen(args, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                start_new_session=True)
        self.procs.append(proc)
        self.refresh_pids()
        return proc

    def run_power(self):
        result = subprocess.run(["sh", str(POWER)], env=dict(self.env, WAYLAND_DISPLAY=DISPLAY),
                                capture_output=True, text=True, timeout=5)
        calls = self.calls.read_text().splitlines() if self.calls.exists() else []
        return result, calls

    def test_power_menu_replaces_launcher_in_this_session(self):
        launcher = self.spawn(DISPLAY)
        result, calls = self.run_power()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotEqual(launcher.wait(timeout=2), 0)
        self.assertTrue(any(call.startswith("fuzzel ") and "--namespace=desktop-power" in call
                            for call in calls), calls)
        self.assertIn("desktop-lock", calls)
        self.assertFalse(any(call.startswith("notify-send ") for call in calls), calls)

    def test_existing_power_menu_is_left_alone(self):
        menu = self.spawn(DISPLAY, menu=True)
        result, calls = self.run_power()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls, [])
        self.assertIsNone(menu.poll())

    def test_picker_in_another_session_is_not_killed_or_suppressing(self):
        other = self.spawn("wayland-other")
        result, calls = self.run_power()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIsNone(other.poll())
        self.assertTrue(any(call.startswith("fuzzel ") for call in calls), calls)
        self.assertIn("desktop-lock", calls)

    def test_stubborn_picker_reports_handoff_failure(self):
        stubborn = self.spawn(DISPLAY, stubborn=True)
        result, calls = self.run_power()
        self.assertEqual(result.returncode, 1)
        self.assertIsNone(stubborn.poll())
        self.assertTrue(any(call.startswith("notify-send ") and "Could not open the power menu" in call
                            for call in calls), calls)
        self.assertFalse(any(call.startswith("fuzzel ") for call in calls), calls)
        self.assertNotIn("desktop-lock", calls)

    def test_no_picker_starts_the_menu(self):
        result, calls = self.run_power()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(any(call.startswith("fuzzel ") for call in calls), calls)
        self.assertIn("desktop-lock", calls)


if __name__ == "__main__":
    unittest.main()
