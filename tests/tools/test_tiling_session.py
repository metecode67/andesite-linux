"""Exercise tiling-session's compositor IPC lifecycle with stubbed programs."""
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
SESSION = TOP / "packages/desktop-tiling/bin/tiling-session"
START = TOP / "packages/desktop-tiling/bin/start-tiling"
WATCH_SRC = TOP / "packages/desktop-tiling/src/session-watch.c"
HELPERS = ("mako", "pipewire", "wireplumber", "pipewire-pulse", "swayidle")


def descendants(root):
    """Return (pid, cmdline) for every live descendant of root."""
    children = {}
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            stat = (entry / "stat").read_text()
            ppid = int(stat.rsplit(")", 1)[1].split()[1])
            cmdline = (entry / "cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace").strip()
        except (OSError, ValueError, IndexError):
            continue
        children.setdefault(ppid, []).append((int(entry.name), cmdline))
    result, todo = [], [root]
    while todo:
        for pid, cmdline in children.get(todo.pop(), ()):
            result.append((pid, cmdline))
            todo.append(pid)
    return result


class SessionServer:
    def __init__(self, path):
        path.unlink(missing_ok=True)
        self.path = path
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.bind(str(path))
        self.sock.listen(1)
        self.conn = None

    def accept(self, timeout=5):
        end = time.monotonic() + timeout
        self.sock.settimeout(0.1)
        while time.monotonic() < end:
            try:
                self.conn, _ = self.sock.accept()
                self.sock.settimeout(None)
                return
            except socket.timeout:
                continue
        raise AssertionError("tiling-session-watch did not connect to the compositor IPC socket")

    def close(self, unlink=True):
        if self.conn:
            self.conn.close()
            self.conn = None
        self.sock.close()
        if unlink:
            self.path.unlink(missing_ok=True)


class TilingSession(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compilers = [cc for cc in ("cc", "gcc") if shutil.which(cc)]
        if not compilers:
            raise unittest.SkipTest("needs a C compiler")
        cls.bin = Path(tempfile.mkdtemp(prefix="andesite-tiling-bin."))
        cls.addClassCleanup(shutil.rmtree, cls.bin, True)
        subprocess.run([compilers[0], "-O2", "-Wall", "-Wextra", "-Werror",
                        "-o", cls.bin / "tiling-session-watch", WATCH_SRC],
                       check=True, timeout=30)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-tiling-session.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def wait(self, condition, message, timeout=8):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if condition():
                return
            time.sleep(0.05)
        self.fail(message)

    def stub(self, directory, name, body):
        path = directory / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(0o755)

    def make_case(self):
        case = self.root / f"case{len(list(self.root.iterdir()))}"
        bin_dir, runtime, state, home = (case / part for part in ("bin", "run", "state", "home"))
        for directory in (bin_dir, runtime, state, home):
            directory.mkdir(parents=True)
        for name in ("dbus-update-activation-environment", "pkill", "notify-send"):
            self.stub(bin_dir, name, "exit 0")
        for name in HELPERS:
            self.stub(bin_dir, name, f'echo $$ >"{state}/{name}.pid"\nexec sleep 300\n')
        pipewire = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        pipewire.bind(str(runtime / "pipewire-0"))
        self.addCleanup(pipewire.close)
        compositor = subprocess.Popen(["sleep", "300"])
        self.addCleanup(self.cleanup_process, compositor)
        return case, bin_dir, runtime, state, home, compositor

    def cleanup_process(self, proc):
        if proc.poll() is None:
            proc.kill()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            pass

    def start_session(self, case, bin_dir, runtime, home, env_extra=None, swaisook=None):
        env = dict(os.environ, HOME=str(home), PATH=f"{bin_dir}:{self.bin}:{os.environ['PATH']}",
                   XDG_RUNTIME_DIR=str(runtime), XDG_CONFIG_HOME=str(home / ".config"))
        env.pop("SWAYSOCK", None)
        env.pop("WAYLAND_DISPLAY", None)
        if env_extra:
            env.update(env_extra)
        log = case / "session.log"
        with log.open("w") as stream:
            proc = subprocess.Popen(["sh", str(SESSION)], cwd=case, env=env,
                                    stdout=stream, stderr=subprocess.STDOUT, start_new_session=True)
        self.addCleanup(self.cleanup_process, proc)
        state = case / "state"
        self.wait(lambda: all((state / f"{name}.pid").exists() for name in HELPERS),
                  "the session helpers did not start")
        pids = {name: int((state / f"{name}.pid").read_text()) for name in HELPERS}
        self.addCleanup(self.cleanup_pids, pids)
        return proc, pids, log

    def cleanup_pids(self, pids):
        for pid in pids.values():
            try:
                os.kill(pid, 9)
            except ProcessLookupError:
                pass

    def socket_path(self, runtime, compositor):
        return runtime / f"sway-ipc.{os.getuid()}.{compositor.pid}.sock"

    def assert_helpers_running(self, proc, pids):
        self.assertIsNone(proc.poll(), "tiling-session exited while the compositor was alive")
        for name, pid in pids.items():
            self.assertTrue(Path(f"/proc/{pid}").exists(), f"{name} exited before compositor exit")

    def assert_stopped(self, proc, pids, log):
        try:
            rc = proc.wait(timeout=6)
        except subprocess.TimeoutExpired:
            self.fail("tiling-session did not exit after the compositor went away\n" + log.read_text())
        self.assertEqual(rc, 0, log.read_text())
        for name, pid in pids.items():
            self.wait(lambda pid=pid: not Path(f"/proc/{pid}").exists(),
                      f"{name} survived the session (pid {pid})", timeout=5)

    def test_normal_shutdown_and_crash_with_stale_socket(self):
        for crash in (False, True):
            with self.subTest(crash=crash):
                case, bin_dir, runtime, state, home, compositor = self.make_case()
                path = self.socket_path(runtime, compositor)
                server = SessionServer(path)
                self.addCleanup(server.close)
                proc, pids, log = self.start_session(
                    case, bin_dir, runtime, home, {"SWAYSOCK": str(path)})
                server.accept()
                self.assert_helpers_running(proc, pids)
                self.assertTrue(any("tiling-session-watch" in cmd for _, cmd in descendants(proc.pid)),
                                "tiling-session-watch is not running")
                server.close(unlink=not crash)
                if crash:
                    self.assertTrue(path.exists(), "the stale socket path was removed by the test")
                self.assert_stopped(proc, pids, log)

    def test_late_ipc_socket_is_followed(self):
        case, bin_dir, runtime, state, home, compositor = self.make_case()
        path = self.socket_path(runtime, compositor)
        proc, pids, log = self.start_session(
            case, bin_dir, runtime, home, {"SWAYSOCK": str(path)})
        time.sleep(0.3)
        self.assert_helpers_running(proc, pids)
        server = SessionServer(path)
        self.addCleanup(server.close)
        server.accept()
        self.assert_helpers_running(proc, pids)
        server.close(unlink=True)
        self.assert_stopped(proc, pids, log)

    def test_missing_ipc_falls_back_to_compositor_process(self):
        case, bin_dir, runtime, state, home, compositor = self.make_case()
        path = self.socket_path(runtime, compositor)
        proc, pids, log = self.start_session(
            case, bin_dir, runtime, home, {"SWAYSOCK": str(path)})
        # Let the existing two-second desktop-status refresh finish, then check
        # that only the helpers and the event-driven watcher remain. No sleep
        # polling child should be started by the session watcher while idle.
        time.sleep(2.4)
        self.assert_helpers_running(proc, pids)
        extra = [(pid, cmdline) for pid, cmdline in descendants(proc.pid) if pid not in pids.values()]
        self.assertTrue(any("tiling-session-watch" in cmdline for _, cmdline in extra),
                        f"no watcher among descendants: {extra}")
        self.assertEqual([item for item in extra if "sleep" in item[1]], [],
                         f"tiling-session polling while idle: {extra}")
        compositor.kill()
        compositor.wait(timeout=5)
        self.assert_stopped(proc, pids, log)

    def test_missing_swaysock_discovers_runtime_ipc(self):
        case, bin_dir, runtime, state, home, compositor = self.make_case()
        path = self.socket_path(runtime, compositor)
        server = SessionServer(path)
        self.addCleanup(server.close)
        proc, pids, log = self.start_session(case, bin_dir, runtime, home)
        server.accept()
        self.assert_helpers_running(proc, pids)
        server.close(unlink=True)
        self.assert_stopped(proc, pids, log)

    def test_direct_console_start_tiling_cleans_up_after_sway_exits(self):
        case, bin_dir, runtime, state, home, compositor = self.make_case()
        self.stub(bin_dir, "dbus-run-session", '[ "$1" = "--" ] && shift\nexec "$@"')
        sway = bin_dir / "sway"
        sway.write_text(f"""#!{sys.executable}
import os, socket, subprocess, time
from pathlib import Path
runtime = Path(os.environ["XDG_RUNTIME_DIR"])
state = Path(os.environ["TEST_STATE"])
path = runtime / f"sway-ipc.{{os.getuid()}}.{{os.getpid()}}.sock"
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(str(path))
srv.listen(1)
env = dict(os.environ, SWAYSOCK=str(path))
proc = subprocess.Popen(["sh", os.environ["TEST_SESSION"]], env=env)
srv.settimeout(5)
conn, _ = srv.accept()
end = time.monotonic() + 5
while time.monotonic() < end and len(list(state.glob("*.pid"))) < 5:
    time.sleep(0.02)
conn.close()
srv.close()
path.unlink()
""")
        sway.chmod(0o755)
        env = dict(os.environ, HOME=str(home), PATH=f"{bin_dir}:{self.bin}:{os.environ['PATH']}",
                   XDG_RUNTIME_DIR=str(runtime), XDG_STATE_HOME=str(case / "state-home"),
                   WLR_BACKENDS="headless", TEST_STATE=str(state), TEST_SESSION=str(SESSION))
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("SWAYSOCK", None)
        result = subprocess.run(["sh", str(START)], env=env, cwd=case,
                                capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.wait(lambda: all((state / f"{name}.pid").exists() for name in HELPERS),
                  "the direct-console helpers did not start")
        pids = {name: int((state / f"{name}.pid").read_text()) for name in HELPERS}
        self.addCleanup(self.cleanup_pids, pids)
        for name, pid in pids.items():
            self.wait(lambda pid=pid: not Path(f"/proc/{pid}").exists(),
                      f"{name} survived the direct-console session (pid {pid})", timeout=5)

    def test_direct_console_signal_stops_helpers_and_watcher(self):
        case, bin_dir, runtime, state, home, compositor = self.make_case()
        path = self.socket_path(runtime, compositor)
        server = SessionServer(path)
        self.addCleanup(server.close)
        proc, pids, log = self.start_session(
            case, bin_dir, runtime, home, {"SWAYSOCK": str(path)})
        server.accept()
        self.assert_helpers_running(proc, pids)
        proc.terminate()
        self.assert_stopped(proc, pids, log)
        self.assertEqual(descendants(proc.pid), [])


if __name__ == "__main__":
    unittest.main()
