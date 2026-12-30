"""Check serial-console login respawning without a real serial port."""
from pathlib import Path
import os
import signal
import subprocess
import tempfile
import time
import unittest


SCRIPT = (Path(__file__).resolve().parents[2] /
          "packages/andesite-init/scripts/serial-getty")


class SerialGetty(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.devices = self.root / "dev"
        self.devices.mkdir()
        for port in ("ttyS0", "hvc0"):
            (self.devices / port).symlink_to("/dev/null")
        self.log = self.root / "getty.log"
        mock = self.root / "agetty"
        mock.write_text("#!/bin/sh\nprintf '%s\\n' \"$*\" >>\"$GETTY_LOG\"\nexit 0\n")
        mock.chmod(0o755)
        self.env = dict(os.environ, PATH=str(self.root) + ":" + os.environ["PATH"],
                        GETTY_LOG=str(self.log))

    def start(self, cmdline):
        f = self.root / "cmdline"
        f.write_text(cmdline + "\n")
        proc = subprocess.Popen(
            ["sh", str(SCRIPT), str(f), str(self.devices)], env=self.env,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True,
        )

        def stop():
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait(timeout=3)

        self.addCleanup(stop)
        return proc

    def launches(self):
        return self.log.read_text().splitlines() if self.log.exists() else []

    def wait_for_launches(self, proc, *arguments):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            rows = self.launches()
            if all(sum(row.endswith(arg) for row in rows) >= 2 for arg in arguments):
                return rows
            self.assertIsNone(proc.poll(), "serial-getty exited instead of respawning")
            time.sleep(0.05)
        self.fail(f"Expected each console to respawn: {arguments}; got {self.launches()}")

    def test_single_console_respawns_after_successful_logout(self):
        proc = self.start("quiet console=ttyS0,9600n8")
        rows = self.wait_for_launches(proc, "-L ttyS0 9600 vt220")
        self.assertTrue(all(row.endswith("-L ttyS0 9600 vt220") for row in rows))

    def test_multiple_consoles_and_missing_device(self):
        proc = self.start("console=tty0 console=ttyS0,115200 console=ttyS9 console=hvc0")
        ports = ("-L ttyS0 115200 vt220", "-L hvc0 115200 vt220")
        rows = self.wait_for_launches(proc, *ports)
        self.assertTrue(all(row.endswith(ports) for row in rows))
        proc.terminate()
        proc.wait(timeout=3)

    def test_no_serial_console_exits_without_starting_getty(self):
        proc = self.start("quiet console=tty0 console=ttyS9")
        self.assertEqual(proc.wait(timeout=3), 0)
        self.assertEqual(self.launches(), [])


if __name__ == "__main__":
    unittest.main()
