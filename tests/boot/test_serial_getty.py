"""Exercise serial login startup, dispatch, and controlling terminals."""
import json
from pathlib import Path
import os
import pty
import shutil
import subprocess
import tempfile
import time
import unittest


INIT = Path(__file__).resolve().parents[2] / "packages/andesite-init"
SCRIPT = INIT / "scripts/serial-getty"
DINIT = os.environ.get("ANDESITE_TEST_DINIT") or shutil.which("dinit")
DINITCTL = os.environ.get("ANDESITE_TEST_DINITCTL") or shutil.which("dinitctl")


# Like util-linux agetty, this child must be the session leader to make its
# terminal the controlling tty and become the foreground process group.
MOCK_GETTY = '''#!/usr/bin/env python3
import fcntl, json, os, pathlib, signal, sys, termios
tty, speed, term = sys.argv[-3:]
pid = os.getpid()
root = pathlib.Path(os.environ["SERIAL_FIXTURE"])
fd = os.open(root / "dev" / tty, os.O_RDWR | os.O_NOCTTY)
fcntl.ioctl(fd, termios.TIOCSCTTY, 1)
os.tcsetpgrp(fd, pid)
assert os.getsid(0) == os.getpgrp() == os.tcgetpgrp(fd) == pid
log = root / (tty + ".jsonl")
count = len(log.read_text().splitlines()) if log.exists() else 0
with log.open("a") as stream:
    stream.write(json.dumps(dict(tty=tty, speed=speed, term=term, pid=pid)) + "\\n")
if os.environ.get("SERIAL_HOLD") == "1" and count % 2 == 1:
    signal.pause()
'''


class SerialGetty(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-serial.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.devices = self.root / "dev"
        self.devices.mkdir()
        for port in ("ttyS0", "hvc0"):
            (self.devices / port).symlink_to("/dev/null")
        self.cmdline = self.root / "cmdline"
        self.log = self.root / "ctl.log"
        self.ctl = self.root / "dinitctl"
        self.ctl.write_text(
            '#!/bin/sh\nprintf "%s\\n" "$*" >>"$SERIAL_FIXTURE/ctl.log"\n'
            '[ "$*" != "${FAIL_CMD:-}" ]\n'
        )
        self.ctl.chmod(0o755)
        getty = self.root / "agetty"
        getty.write_text(MOCK_GETTY)
        getty.chmod(0o755)
        self.env = dict(os.environ, PATH=str(self.root) + os.pathsep + os.environ["PATH"],
                        SERIAL_FIXTURE=str(self.root))

    def dispatch(self, action, cmdline, **extra_env):
        self.cmdline.write_text(cmdline + "\n")
        self.log.unlink(missing_ok=True)
        r = subprocess.run(
            ["sh", SCRIPT, action, self.cmdline, self.devices],
            env=dict(self.env, **extra_env), capture_output=True, text=True, timeout=3,
        )
        return r, self.log.read_text().splitlines() if self.log.exists() else []

    def new_terminal(self, port):
        master, slave = pty.openpty()
        self.addCleanup(os.close, slave)
        self.addCleanup(os.close, master)
        path = self.devices / port
        path.unlink()
        path.symlink_to(os.ttyname(slave))

    def sessions(self, port):
        path = self.root / (port + ".jsonl")
        return [json.loads(line) for line in path.read_text().splitlines()] if path.exists() else []

    def test_dispatches_distinct_present_serial_devices(self):
        args = "quiet console=tty0 console=ttyS0,9600n8 console=ttyS9 console=hvc0 console=ttyS0,19200"
        r, calls = self.dispatch("start", args)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(calls, ["start serial-getty-port@ttyS0-9600", "start serial-getty-port@hvc0-115200"])

        (self.devices / "ttyS0").unlink()
        r, calls = self.dispatch("stop", args)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(calls, ["stop --ignore-unstarted serial-getty-port@ttyS0-9600",
                                 "stop --ignore-unstarted serial-getty-port@ttyS9-115200",
                                 "stop --ignore-unstarted serial-getty-port@hvc0-115200"])

    def test_start_failure_rolls_back_partial_activation(self):
        r, calls = self.dispatch("start", "console=ttyS0 console=hvc0",
                                 FAIL_CMD="start serial-getty-port@hvc0-115200")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertEqual(calls, ["start serial-getty-port@ttyS0-115200", "start serial-getty-port@hvc0-115200",
                                 "stop --ignore-unstarted serial-getty-port@ttyS0-115200",
                                 "stop --ignore-unstarted serial-getty-port@hvc0-115200"])

    def test_no_serial_console_starts_no_login_process(self):
        r, calls = self.dispatch("start", "quiet console=tty0 console=ttyS9")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(calls, [])
        self.assertEqual(self.sessions("ttyS0"), [])

    def test_port_getty_is_the_session_leader(self):
        self.new_terminal("ttyS0")
        for _ in range(2):  # a successful logout leaves the terminal available for the next login
            r = subprocess.run(
                ["sh", SCRIPT, "port", "ttyS0-9600"], env=self.env, capture_output=True,
                text=True, start_new_session=True, timeout=3,
            )
            self.assertEqual(r.returncode, 0, r.stderr)
        rows = self.sessions("ttyS0")
        self.assertEqual([(s["tty"], s["speed"], s["term"]) for s in rows],
                         [("ttyS0", "9600", "vt220")] * 2)
        self.assertNotEqual(rows[0]["pid"], rows[1]["pid"])

    @unittest.skipUnless(DINIT and DINITCTL, "needs dinit and dinitctl for an isolated user manager")
    def test_dinit_restart_and_stop(self):
        self.new_terminal("ttyS0")
        self.new_terminal("hvc0")
        self.cmdline.write_text("console=ttyS0,9600n8 console=hvc0\n")
        self.ctl.unlink()
        self.ctl.symlink_to(Path(DINITCTL).resolve())  # use real service control only in this fixture
        # package() installs this source as executable; mirror that in the fixture.
        boot_script = self.root / "serial-getty"
        shutil.copyfile(SCRIPT, boot_script)
        boot_script.chmod(0o755)
        service_dir = self.root / "services"
        service_dir.mkdir()
        for name in ("keeper", "sysinit", "services", "network"):
            (service_dir / name).write_text("type = internal\nrestart = false\n")
        for file in ("serial-getty", "serial-getty-port"):
            desc = (INIT / "services" / file).read_text()
            # The upstream version does not include Andesite's cosmetic description patch.
            desc = "\n".join(line for line in desc.splitlines() if not line.startswith("description = ")) + "\n"
            desc = desc.replace("/usr/lib/andesite/boot/serial-getty", str(boot_script))
            for action in ("start", "stop"):
                desc = desc.replace(f"{boot_script} {action}\n",
                                    f"{boot_script} {action} {self.cmdline} {self.devices}\n")
            (service_dir / file).write_text(desc)
        sock = self.root / "control"
        env = dict(self.env, DINIT_SOCKET_PATH=str(sock), SERIAL_HOLD="1")
        logfile = self.root / "dinit.log"
        envfile = self.root / "environment"
        envfile.touch()

        def ctl(*args, check=True):
            r = subprocess.run([DINITCTL, "-p", sock, *args], env=env, text=True,
                               capture_output=True, timeout=8)
            if check:
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr + logfile.read_text())
            return r

        def wait_for(predicate):
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                if predicate():
                    return
                self.assertIsNone(manager.poll(), logfile.read_text())
                time.sleep(0.05)
            self.fail(logfile.read_text())

        with logfile.open("w") as output:
            manager = subprocess.Popen(
                [DINIT, "-u", "-p", sock, "-d", service_dir, "-e", envfile, "keeper"],
                env=env, stdout=output, stderr=output, start_new_session=True,
            )
            try:
                wait_for(sock.exists)
                ctl("start", "serial-getty")
                for port, speed in (("ttyS0", "9600"), ("hvc0", "115200")):
                    wait_for(lambda: len(self.sessions(port)) >= 2)
                    self.assertEqual([row["speed"] for row in self.sessions(port)], [speed, speed])
                (self.devices / "ttyS0").unlink()
                ctl("stop", "serial-getty")
                for port, speed in (("ttyS0", "9600"), ("hvc0", "115200")):
                    self.assertNotEqual(ctl("is-started", f"serial-getty-port@{port}-{speed}",
                                            check=False).returncode, 0)
                    self.assertFalse(Path(f"/proc/{self.sessions(port)[-1]['pid']}").exists())
                # No real-port case remains done without a restart loop.
                self.cmdline.write_text("console=tty0 console=ttyS9\n")
                ctl("start", "serial-getty")
                time.sleep(1.2)
                ctl("is-started", "serial-getty")
                for port in ("ttyS0", "hvc0"):
                    self.assertEqual(len(self.sessions(port)), 2)
                ctl("stop", "serial-getty")

                # A system shutdown also has to stop live port instances. Use
                # the remaining terminal to exercise another activation/logout.
                self.cmdline.write_text("console=hvc0\n")
                ctl("start", "serial-getty")
                wait_for(lambda: len(self.sessions("hvc0")) >= 4)
                live_pid = self.sessions("hvc0")[-1]["pid"]
                ctl("shutdown")
                self.assertEqual(manager.wait(timeout=8), 0, logfile.read_text())
                self.assertFalse(Path(f"/proc/{live_pid}").exists())
            finally:
                if manager.poll() is None:
                    try:
                        ctl("shutdown", check=False)
                    finally:
                        try:
                            manager.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            manager.terminate()
                            manager.wait(timeout=3)


if __name__ == "__main__":
    unittest.main()
