"""Test the shipped GPU probe supervisor with a fake driver, not /dev/dri."""
import ctypes
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
import time
import unittest


GREETER = Path(__file__).resolve().parents[2] / 'src/shell/greeter'


@unittest.skipUnless(shutil.which('cc'), 'host C compiler is required')
class GPUProbe(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix='andesite-probe-tests.')
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        (cls.root / 'driver.c').write_text(r'''
#include "probe-nodes.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
/* Arguments are delay-ms:outcome. A bad driver can block the very signal
 * that would have been its watchdog if run in the supervisor process. */
static int check(const char *arg)
{
	unsigned delay; char outcome;
	if (sscanf(arg, "%u:%c", &delay, &outcome) != 2) _exit(1);
	FILE *log = fopen(getenv("GPU_PROBE_LOG"), "a");
	if (!log) _exit(1);
	fprintf(log, "%ld %s\n", (long)getpid(), arg);
	fclose(log);
	if (outcome == 'c') raise(SIGKILL);
	sigset_t mask;
	sigemptyset(&mask); sigaddset(&mask, SIGALRM); sigaddset(&mask, SIGTERM);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	usleep(delay * 1000);
	return outcome == 'y';
}
int main(int argc, char **argv)
{
	return !probe_nodes(argv+1, (size_t)(argc-1), check, 800, 150);
}
''')
        cls.bin = cls.root / 'gpu-probe'
        subprocess.run(['cc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                        '-I', str(GREETER), str(GREETER / 'probe-nodes.c'),
                        str(cls.root / 'driver.c'), '-o', str(cls.bin)], check=True)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=self.root)
        self.addCleanup(tmp.cleanup)
        self.log = Path(tmp.name) / 'probes'
        self.log.touch()
        self.env = dict(os.environ, GPU_PROBE_LOG=str(self.log))

    def rows(self):
        return [line.split() for line in self.log.read_text().splitlines()]

    def check(self, args, code, opened=None):
        proc = subprocess.run([self.bin, *args], env=self.env, timeout=2)
        self.assertEqual(proc.returncode, code)
        rows = self.rows()
        if opened is not None:
            self.assertCountEqual([arg for _, arg in rows], opened)
        for pid, _ in rows:
            self.assertFalse(Path('/proc', pid).exists(), f'probe child {pid} was not reaped')

    def test_fast_first_gpu_does_not_wake_second(self):
        self.check(['1:y', '5000:n'], 0, ['1:y'])

    def test_unresponsive_first_gpu_does_not_hide_second(self):
        self.check(['5000:n', '30:y'], 0, ['5000:n', '30:y'])

    def test_slow_success_is_not_cut_off_when_next_gpu_fails(self):
        self.check(['420:y', '1:n'], 0, ['420:y', '1:n'])

    def test_crashed_driver_does_not_hide_next_gpu(self):
        self.check(['1:c', '25:y'], 0, ['1:c', '25:y'])

    def test_all_stalled_drivers_are_killed_and_reaped(self):
        self.check(['5000:n', '6000:n'], 1, ['5000:n', '6000:n'])

    def test_no_nodes_or_only_unsupported_nodes(self):
        self.check([], 1, [])
        self.check(['1:n'], 1, ['1:n'])

    def test_stopping_supervisor_stops_its_driver(self):
        # Mirror sessiond's reaper role so the intentionally orphaned fixture
        # is collected here even under a container init that does not reap.
        libc = ctypes.CDLL(None)
        get_subreaper, set_subreaper = 37, 36
        old = ctypes.c_int()
        self.assertEqual(libc.prctl(get_subreaper, ctypes.byref(old), 0, 0, 0), 0)
        self.assertEqual(libc.prctl(set_subreaper, 1, 0, 0, 0), 0)
        self.addCleanup(libc.prctl, set_subreaper, old.value, 0, 0, 0)
        proc = subprocess.Popen([self.bin, '8000:n'], env=self.env)
        pid = None
        try:
            deadline = time.monotonic() + 1
            while not self.rows() and time.monotonic() < deadline:
                time.sleep(.01)
            rows = self.rows()
            self.assertEqual(len(rows), 1)
            pid = int(rows[0][0])
            proc.terminate()
            proc.wait(timeout=1)
            until = time.monotonic() + 1
            while time.monotonic() < until:
                child, status = os.waitpid(pid, os.WNOHANG)
                if child:
                    pid = None
                    self.assertEqual(os.waitstatus_to_exitcode(status), -signal.SIGKILL)
                    break
                time.sleep(.01)
            else:
                self.fail('driver survived the terminated probe supervisor')
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
            if pid is not None:
                try:
                    child, _ = os.waitpid(pid, os.WNOHANG)
                    if not child:
                        os.kill(pid, signal.SIGKILL)
                        os.waitpid(pid, 0)
                except ChildProcessError:
                    pass


if __name__ == '__main__':
    unittest.main()
