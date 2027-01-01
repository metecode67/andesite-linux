"""Exercise andesite-sessiond's socket loop with a fake greeter child."""
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
SESSIOND = TOP / "src/shell/greeter/sessiond.c"

# Include the production sessiond code unchanged (apart from main's name), so
# the test drives the real request parsing, delayed replies and event loop
# without needing root, a terminal, or real accounts.
HARNESS = r'''
#define main sessiond_program_main
#include "sessiond.c"
#undef main

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const char *path = argv[1];
    greeter_uid = getuid();
    vt = 1;
    const char *initial = getenv("SESSIOND_TEST_FAILURES");
    if (initial)
        failures = (unsigned)strtoul(initial, NULL, 10);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGHUP);
    sigaddset(&set, SIGCHLD);
    sigprocmask(SIG_BLOCK, &set, NULL);
    sigfd = signalfd(-1, &set, SFD_CLOEXEC | SFD_NONBLOCK);
    if (sigfd < 0)
        return 2;

    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(path) >= sizeof a.sun_path)
        return 2;
    strcpy(a.sun_path, path);
    unlink(path);
    listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    umask(077);
    if (listener < 0 || bind(listener, (struct sockaddr *)&a, sizeof a) || listen(listener, 8))
        return 2;
    umask(022);

    pid_t child = fork();
    if (child < 0)
        return 2;
    if (child == 0) {
        close(listener);
        close(sigfd);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        setpgid(0, 0);
        for (;;)
            pause();
    }
    int status = service_loop(child, true);
    if (client >= 0)
        close(client);
    close(listener);
    close(sigfd);
    unlink(path);
    printf("stopping=%d signaled=%d\n", stopping, WIFSIGNALED(status));
    return 0;
}
'''


class Sessiond(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not shutil.which("cc"):
            raise unittest.SkipTest("needs a C compiler")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-sessiond-test.")
        harness = Path(cls.tmp.name) / "harness.c"
        harness.write_text(HARNESS)
        cls.binary = Path(cls.tmp.name) / "harness"
        result = subprocess.run(
            ["cc", "-O2", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-I", str(SESSIOND.parent), str(harness), "-lcrypt", "-o", str(cls.binary)],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the sessiond harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def start(self, failures=0):
        scratch = tempfile.TemporaryDirectory(prefix="andesite-sessiond-run.")
        self.addCleanup(scratch.cleanup)
        path = str(Path(scratch.name) / "socket")
        env = dict(os.environ, SESSIOND_TEST_FAILURES=str(failures))
        proc = subprocess.Popen([str(self.binary), path], env=env, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)
        self.addCleanup(self.kill, proc)
        deadline = time.monotonic() + 3
        while not os.path.exists(path):
            if proc.poll() is not None:
                out, err = proc.communicate()
                self.fail(f"sessiond harness exited early: {out}{err}")
            if time.monotonic() > deadline:
                self.fail("sessiond harness did not create its socket")
            time.sleep(0.01)
        return proc, path

    @staticmethod
    def kill(proc):
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        proc.wait(timeout=3)
        for stream in (proc.stdout, proc.stderr):
            if stream and not stream.closed:
                stream.close()

    def connect(self, path):
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        sock.settimeout(6)
        sock.connect(path)
        self.addCleanup(sock.close)
        return sock

    @staticmethod
    def send_request(sock, *parts):
        sock.send(b"".join(part.encode() + b"\0" for part in parts))

    @staticmethod
    def read_reply(sock):
        data = sock.recv(65536)
        if not data:
            raise AssertionError("connection closed without a reply")
        values = [part.decode() for part in data.split(b"\0")[:-1]]
        if not values:
            raise AssertionError("empty reply")
        return values

    def test_wrong_password_reply_does_not_block_another_request(self):
        proc, path = self.start()
        first = self.connect(path)
        started = time.monotonic()
        self.send_request(first, "login", "no-such-account", "wrong", "andesite")
        # Let the event loop accept and queue the delayed reply before the second connection.
        time.sleep(0.15)

        second = self.connect(path)
        status_started = time.monotonic()
        self.send_request(second, "status")
        status_reply = self.read_reply(second)
        status_elapsed = time.monotonic() - status_started
        self.assertEqual(status_reply[0], "ok")
        self.assertLess(status_elapsed, 0.5, "status waited for the failed-login backoff")

        first.settimeout(0.05)
        with self.assertRaises(socket.timeout):
            first.recv(1)
        first.settimeout(3)

        # The second connection can go away; the first one still gets its reply
        # after the 1 s initial backoff and remains usable for the next request.
        second.close()
        reply = self.read_reply(first)
        elapsed = time.monotonic() - started
        self.assertEqual(reply[0], "error")
        self.assertIn("did not work", reply[1])
        self.assertGreaterEqual(elapsed, 0.8, "failed-login slowdown was removed")
        self.assertLess(elapsed, 2.0)
        self.send_request(first, "status")
        self.assertEqual(self.read_reply(first)[0], "ok")
        self.assertIsNone(proc.poll())

    def test_later_failed_login_reply_keeps_original_backoff(self):
        # The fifth failure keeps the server's original 5 s delay (it was
        # wrongly capped at 4 s to fit a short client deadline).
        proc, path = self.start(failures=4)
        sock = self.connect(path)
        started = time.monotonic()
        self.send_request(sock, "login", "no-such-account", "wrong", "andesite")
        reply = self.read_reply(sock)
        elapsed = time.monotonic() - started
        self.assertEqual(reply[0], "error")
        self.assertIn("did not work", reply[1])
        self.assertGreaterEqual(elapsed, 4.8, "the original 5 s backoff was shortened")
        self.assertLess(elapsed, 6.5)
        self.assertIsNone(proc.poll())

    def test_stop_signal_is_handled_while_reply_is_pending(self):
        proc, path = self.start(failures=4)
        sock = self.connect(path)
        self.send_request(sock, "login", "no-such-account", "wrong", "andesite")
        time.sleep(0.15)
        started = time.monotonic()
        os.kill(proc.pid, signal.SIGTERM)
        out, err = proc.communicate(timeout=2)
        elapsed = time.monotonic() - started
        self.assertEqual(proc.returncode, 0, err)
        self.assertLess(elapsed, 1.5, "sessiond waited for the pending backoff reply")
        self.assertIn("stopping=1", out)


if __name__ == "__main__":
    unittest.main()
