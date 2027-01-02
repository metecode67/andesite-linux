"""The developer stand-in for sessiond survives damaged requests and closes clients."""
from pathlib import Path
import os
import socket
import subprocess
import sys
import tempfile
import time
import unittest

TOP = Path(__file__).resolve().parents[2]
SCRIPT = TOP / "src/shell/greeter/fake-sessiond.py"


class FakeSessiond(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="fake-sessiond.")
        self.addCleanup(tmp.cleanup)
        self.path = os.path.join(tmp.name, "sessiond")
        self.proc = subprocess.Popen(
            [sys.executable, "-B", str(SCRIPT), self.path],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        self.addCleanup(self.stop_server)
        deadline = time.monotonic() + 5
        while not os.path.exists(self.path):
            if self.proc.poll() is not None:
                self.fail("fake-sessiond exited before creating its socket")
            if time.monotonic() >= deadline:
                self.fail("fake-sessiond did not create its socket")
            time.sleep(0.01)
        # bind() creates the pathname just before listen().
        time.sleep(0.05)

    def stop_server(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)

    def connect(self):
        client = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        client.settimeout(2)
        try:
            client.connect(self.path)
        except Exception:
            client.close()
            raise
        return client

    def send(self, client, data):
        sent = client.send(data)
        self.assertEqual(sent, len(data))

    def reply(self, client):
        data = client.recv(65536)
        self.assertTrue(data, "server closed without replying")
        self.assertTrue(data.endswith(b"\0"), data)
        return data[:-1].decode("utf-8").split("\0")

    def request(self, data):
        with self.connect() as client:
            self.send(client, data)
            return self.reply(client)

    def fd_count(self):
        return len(os.listdir(f"/proc/{self.proc.pid}/fd"))

    def wait_for_fds(self, baseline):
        deadline = time.monotonic() + 2
        while self.fd_count() != baseline and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(self.fd_count(), baseline)

    def assert_error(self, reply, message=None):
        self.assertEqual(reply[:1], ["error"], reply)
        if message is not None:
            self.assertEqual(reply[1:2], [message], reply)

    def test_valid_requests_and_field_counts(self):
        with self.connect() as client:
            self.send(client, b"users\0")
            reply = self.reply(client)
            self.assertEqual(reply[:2], ["ok", "ada"])
            self.assertIn("guest", reply)
            self.assertEqual(reply[-1], "none")

            self.send(client, b"status\0")
            self.assertEqual(self.reply(client), ["ok", "", "ada", "andesite"])

            self.send(client, b"login\0ada\0test\0andesite\0")
            self.assertEqual(self.reply(client), ["ok"])
            self.send(client, b"login\0ada\0wrong\0andesite\0")
            self.assert_error(self.reply(client), "The password is wrong. Please try again.")

            self.send(client, b"setup-done\0ada\0test\0dark\0ember\0taskbar\0no\0")
            self.assertEqual(self.reply(client), ["ok"])
            self.send(client, b"setup-done\0ada\0wrong\0dark\0ember\0taskbar\0no\0")
            self.assert_error(self.reply(client), "The password is wrong. Please try again.")

            for command in (b"poweroff\0", b"reboot\0", b"suspend\0"):
                self.send(client, command)
                self.assertEqual(self.reply(client), ["ok"])

            self.send(client, b"unknown\0")
            self.assert_error(self.reply(client), "Unknown request.")
            for malformed in (
                b"users\0extra\0",
                b"status\0extra\0",
                b"poweroff\0extra\0",
                b"login\0ada\0test\0",
                b"login\0ada\0test\0andesite\0extra\0",
                b"setup-done\0ada\0test\0dark\0ember\0taskbar\0",
            ):
                self.send(client, malformed)
                self.assert_error(self.reply(client), "Unknown request.")
        self.assertIsNone(self.proc.poll())

    def test_damaged_packets_get_errors_and_do_not_kill_the_server(self):
        with self.connect() as client:
            for malformed in (
                b"users\0\xff\0",
                b"users",
                b"x" * 65536 + b"\0",
                b"x\0" * 17,
            ):
                self.send(client, malformed)
                self.assert_error(self.reply(client), "Malformed request.")
                self.assertIsNone(self.proc.poll())
            self.send(client, b"users\0")
            self.assertEqual(self.reply(client)[:2], ["ok", "ada"])
        self.assertIsNone(self.proc.poll())
        self.assertEqual(self.request(b"status\0")[:1], ["ok"])

    def test_client_close_releases_server_file_descriptors(self):
        baseline = self.fd_count()
        with self.connect() as client:
            self.send(client, b"status\0")
            self.assertEqual(self.reply(client)[:1], ["ok"])
        self.wait_for_fds(baseline)

        # A client that disconnects without sending anything is closed too.
        # A following request makes the single-threaded server accept and close
        # the queued empty connection before it can answer, so polling the fd
        # count afterwards cannot mistake the still-queued client for a closed one.
        self.connect().close()
        self.assertEqual(self.request(b"status\0")[:1], ["ok"])
        self.wait_for_fds(baseline)

        for _ in range(20):
            self.assertEqual(self.request(b"users\0")[:2], ["ok", "ada"])
        self.wait_for_fds(baseline)
        self.assertIsNone(self.proc.poll())


if __name__ == "__main__":
    unittest.main()
