#!/usr/bin/env python3
"""End-to-end tests of andesite-splash's client, daemon and passphrase prompt.

Builds a copy of splash.c with the socket and /dev directories pointed into a
temporary directory, gives it a pty as tty1, and drives the real client and
daemon in text mode. No DRM device or root access is needed.
"""
import os
import pathlib
import pty
import select
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent


def compile_splash(tmp):
    run, dev = tmp / "run", tmp / "dev"
    run.mkdir()
    dev.mkdir()
    master, slave = pty.openpty()
    os.symlink(os.ttyname(slave), dev / "tty1")
    binary = tmp / "andesite-splash"
    cc = os.environ.get("CC", "cc")
    cmd = [cc, "-std=gnu11", "-Wall", "-Wextra", "-O2", "-g",
           f'-DASSETS="{HERE / "assets"}"',
           f'-DSOCKET_DIR="{run}"', f'-DDEV_DIR="{dev}"',
           "-o", str(binary), str(HERE / "splash.c"), "-lm"]
    subprocess.run(cmd, check=True, cwd=HERE)
    return binary, run, dev, master, slave


def daemon_pids(binary):
    found = []
    want = str(binary).encode()
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/cmdline", "rb") as f:
                argv = f.read().split(b"\0")
        except OSError:
            continue
        if len(argv) >= 2 and argv[0] == want and argv[1] == b"daemon":
            found.append(int(entry))
    return found


def kill_daemons(binary):
    for pid in daemon_pids(binary):
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass


def wait_for(predicate, timeout=3.0, what="condition"):
    end = time.time() + timeout
    while time.time() < end:
        if predicate():
            return
        time.sleep(0.02)
    raise AssertionError(f"timed out waiting for {what}")


class Test:
    def __init__(self, binary, run, dev, master, slave):
        self.binary, self.run, self.dev = binary, run, dev
        self.master, self.slave = master, slave
        self.socket = run / "splash"
        self.output = b""

    def command(self, *args, check=True, timeout=5):
        result = subprocess.run([str(self.binary), *args], capture_output=True, timeout=timeout)
        if check and result.returncode != 0:
            raise AssertionError(f"{args}: exit {result.returncode}: {result.stderr!r}")
        return result

    def start_daemon(self):
        self.command("daemon", "--text")
        wait_for(lambda: self.socket.exists() and stat.S_ISSOCK(self.socket.stat().st_mode), what="splash socket")
        mode = stat.S_IMODE(self.socket.stat().st_mode)
        assert mode == 0o700, f"socket mode {mode:o}"
        wait_for(lambda: daemon_pids(self.binary), what="splash daemon process")

    def read_pty(self, timeout=0.2):
        ready, _, _ = select.select([self.master], [], [], timeout)
        if not ready:
            return b""
        try:
            data = os.read(self.master, 4096)
        except OSError:
            return b""
        self.output += data
        return data

    def expect_pty(self, text, timeout=3.0):
        want = text.encode() if isinstance(text, str) else text
        end = time.time() + timeout
        while want not in self.output and time.time() < end:
            self.read_pty(0.05)
        if want not in self.output:
            raise AssertionError(f"pty output missing {want!r}; got {self.output!r}")

    def ask(self, command, prompt, typed, answer):
        """Run a password/retry client, wait for its prompt, type into tty1."""
        proc = subprocess.Popen([str(self.binary), command, prompt], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            self.expect_pty(prompt + ": ", 3)
            os.write(self.master, typed)
            out, err = proc.communicate(timeout=5)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        assert proc.returncode == 0, err
        assert out == answer, f"{command}: got {out!r}, want {answer!r}"

    def quit(self):
        if self.socket.exists():
            result = subprocess.run([str(self.binary), "quit"], capture_output=True, timeout=5)
            if result.returncode != 0:
                raise AssertionError(f"quit failed: {result.returncode} {result.stderr!r}")
        wait_for(lambda: not self.socket.exists(), what="socket removal")
        wait_for(lambda: not daemon_pids(self.binary), what="daemon exit")


def run(binary, run_dir, dev_dir, master, slave):
    t = Test(binary, run_dir, dev_dir, master, slave)

    # Without a daemon, clients say so and leave the console alone.
    assert t.command(check=False).returncode == 2
    assert t.command("--help").returncode == 0
    assert t.command("nonsense", check=False).returncode == 2
    for args in (("message", "hello"), ("progress", "10"), ("quit",)):
        assert t.command(*args, check=False).returncode == 3

    # A socket file left by a dead daemon is removed by quit.
    t.socket.write_text("stale")
    assert t.command("quit", check=False).returncode == 3
    assert not t.socket.exists()

    t.start_daemon()
    inode = t.socket.stat().st_ino

    # A second daemon sees the first and returns without replacing it.
    t.command("daemon", "--text")
    time.sleep(0.1)
    assert t.socket.stat().st_ino == inode
    t.command("message", "still alive")
    t.expect_pty("still alive")

    # A client that connects and sends nothing must not delay other commands.
    idle = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    idle.connect(str(t.socket))
    time.sleep(0.05)  # let the daemon accept the idle socket
    try:
        started = time.monotonic()
        t.command("message", "after idle client")
        elapsed = time.monotonic() - started
    finally:
        idle.close()
    assert elapsed < 0.5, f"message waited {elapsed:.2f}s behind an idle connection"
    t.expect_pty("after idle client")

    # Messages go to tty1 in text mode; control characters cannot inject lines.
    t.command("message", "one\ntwo\tthree")
    t.expect_pty("one two three")
    t.command("progress", "42", "checking")
    t.command("progress", "not-a-number")
    t.command("hide")
    t.command("message", "hidden message")
    t.expect_pty("hidden message")
    t.command("show")

    # The real passphrase flow: prompting, backspace in UTF-8, Ctrl+U, retry.
    # Keep UTF-8 deletion separate: a subsequent Ctrl+U would erase a stray byte.
    t.ask("password", "Unlock the disk", b"A\xc3\xa9\x7fB\n", b"AB")
    t.ask("password", "Clear the line", b"discard\x15ok\x7f!\n", b"o!")
    t.ask("retry", "Try again", b"caf\xc3\xa9\n", b"caf\xc3\xa9")
    t.expect_pty("That was not right. Try again: ")
    # The Linux console's F1-F5 sequences are not passphrase characters.
    t.ask("password", "Function key", b"\x1b[[Aok\x1b[[E\n", b"ok")

    t.quit()

    # After quit, commands report that no splash is running again.
    assert t.command("message", "gone", check=False).returncode == 3


def main():
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="andesite-splash-"))
    master = slave = None
    binary = None
    try:
        binary, run_dir, dev_dir, master, slave = compile_splash(tmp)
        run(binary, run_dir, dev_dir, master, slave)
    finally:
        if binary is not None:
            if (tmp / "run" / "splash").exists():
                subprocess.run([str(binary), "quit"], capture_output=True, timeout=5)
            kill_daemons(binary)
        for fd in (master, slave):
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    pass
        shutil.rmtree(tmp, ignore_errors=True)
    print("splash protocol tests passed")


if __name__ == "__main__":
    main()
