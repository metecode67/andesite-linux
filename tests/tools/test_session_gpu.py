"""Check the desktop session bounds gpu-check before starting the compositor."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import time
import unittest


TOP = Path(__file__).resolve().parents[2]
SHELL = TOP / "src/shell/shell"


@unittest.skipUnless(shutil.which("cc") and shutil.which("pkg-config") and
                     subprocess.run(["pkg-config", "--exists", "gio-2.0", "gio-unix-2.0"]).returncode == 0,
                     "needs host compiler and GIO development files")
class SessionGpuCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scratch = tempfile.TemporaryDirectory(prefix="andesite-session-gpu.")
        root = Path(cls.scratch.name)
        cls.binary = root / "andesite-session"
        cflags = subprocess.check_output(["pkg-config", "--cflags", "gio-2.0", "gio-unix-2.0"], text=True).split()
        libs = subprocess.check_output(["pkg-config", "--libs", "gio-2.0", "gio-unix-2.0"], text=True).split()
        common = ["cc", "-std=gnu11", "-O2", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                  "-Wno-unused-parameter", "-Wno-missing-field-initializers", f"-I{SHELL}", *cflags,
                  str(SHELL / "session.c"), str(SHELL / "session-config.c"), str(SHELL / "portal.c")]
        subprocess.run([*common, *libs, "-o", str(cls.binary)], check=True, timeout=60)
        # Exercise the old-kernel / unavailable-pidfd path explicitly and
        # reject the previous unbounded waitpid after a timed-out probe.
        wrapper = root / "fallback.c"
        wrapper.write_text(r'''#include <errno.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
long __wrap_syscall(long number, ...)
{
    errno = ENOSYS;
    return -1;
}
pid_t __real_waitpid(pid_t pid, int *status, int options);
pid_t __wrap_waitpid(pid_t pid, int *status, int options)
{
    if (!(options & WNOHANG))
        _Exit(81);
    return __real_waitpid(pid, status, options);
}
''')
        cls.fallback = root / "andesite-session-fallback"
        subprocess.run([*common, str(wrapper), "-Wl,--wrap=waitpid", "-Wl,--wrap=syscall",
                        *libs, "-o", str(cls.fallback)], check=True, timeout=60)

    @classmethod
    def tearDownClass(cls):
        cls.scratch.cleanup()

    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory(prefix="andesite-session-gpu-run.")
        self.addCleanup(self.scratch.cleanup)
        self.home = Path(self.scratch.name)
        self.bin = self.home / "bin"
        self.bin.mkdir()
        self.runtime = self.home / "runtime"
        self.runtime.mkdir(mode=0o700)
        self.capture = self.home / "captured"
        self.env = dict(os.environ, HOME=str(self.home), XDG_RUNTIME_DIR=str(self.runtime),
                        XDG_STATE_HOME=str(self.home / "state"),
                        PATH=f"{self.bin}:{os.environ['PATH']}", CAPTURE=str(self.capture))
        for key in ("WAYLAND_DISPLAY", "ANDESITE_SESSION", "WLR_RENDERER", "GSK_RENDERER", "LIBGL_ALWAYS_SOFTWARE",
                    "WLR_NO_HARDWARE_CURSORS", "ANDESITE_GPU_CHECK"):
            self.env.pop(key, None)
        self.stub("dbus-run-session", """#!/bin/sh
{
    printf 'WLR_RENDERER=%s\\n' "${WLR_RENDERER-}"
    printf 'GSK_RENDERER=%s\\n' "${GSK_RENDERER-}"
    printf 'LIBGL_ALWAYS_SOFTWARE=%s\\n' "${LIBGL_ALWAYS_SOFTWARE-}"
} >"$CAPTURE"
exit 0
""")

    def stub(self, name, text):
        path = self.bin / name
        path.write_text(text)
        path.chmod(0o755)
        return path

    def run_session(self, probe, seconds=6, binary=None):
        self.env["ANDESITE_GPU_CHECK"] = str(probe)
        began = time.monotonic()
        result = subprocess.run([str(binary or self.binary)], env=self.env, capture_output=True, text=True, timeout=seconds)
        return result, time.monotonic() - began

    def captured(self):
        lines = self.capture.read_text().splitlines()
        return dict(line.split("=", 1) for line in lines)

    def test_working_probe_keeps_graphics(self):
        probe = self.stub("gpu-check", "#!/bin/sh\nexit 0\n")
        result, _ = self.run_session(probe)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.captured(), {"WLR_RENDERER": "", "GSK_RENDERER": "", "LIBGL_ALWAYS_SOFTWARE": ""})

    def test_failing_probe_falls_back_to_software(self):
        probe = self.stub("gpu-check", "#!/bin/sh\nexit 1\n")
        result, _ = self.run_session(probe)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.captured(), {
            "WLR_RENDERER": "pixman", "GSK_RENDERER": "cairo", "LIBGL_ALWAYS_SOFTWARE": "1",
        })

    def test_slow_working_probe_is_not_rejected_at_login(self):
        # A valid adapter can need the last second of the greeter budget.
        probe = self.stub("gpu-check", "#!/bin/sh\nexec sleep 2.35\n")
        result, _ = self.run_session(probe)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.captured(), {"WLR_RENDERER": "", "GSK_RENDERER": "", "LIBGL_ALWAYS_SOFTWARE": ""})

    def test_missing_probe_falls_back_to_software(self):
        result, _ = self.run_session(self.bin / "missing")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.captured(), {
            "WLR_RENDERER": "pixman", "GSK_RENDERER": "cairo", "LIBGL_ALWAYS_SOFTWARE": "1",
        })

    def test_hanging_probe_is_killed_and_falls_back_to_software(self):
        self.hang(self.binary)

    def test_hanging_probe_without_pidfd_does_not_wait_forever(self):
        self.hang(self.fallback)

    def hang(self, binary):
        self.env["PROBE_PID"] = str(self.home / "probe.pid")
        probe = self.stub("gpu-check", '#!/bin/sh\necho $$ >"$PROBE_PID"\nexec sleep 30\n')
        result, elapsed = self.run_session(probe, seconds=5, binary=binary)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertLess(elapsed, 4.5)
        self.assertEqual(self.captured(), {
            "WLR_RENDERER": "pixman", "GSK_RENDERER": "cairo", "LIBGL_ALWAYS_SOFTWARE": "1",
        })
        pid = int((self.home / "probe.pid").read_text())
        self.assertFalse(Path("/proc", str(pid)).exists(), f"probe child {pid} was not reaped")


if __name__ == "__main__":
    unittest.main()
