"""Rootless tests for the manual, two-endpoint desktop benchmark."""
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock


TOOL = Path(__file__).resolve().parents[1] / "perf" / "idle-process"
sample = runpy.run_path(str(TOOL))["sample"]


def fixture(path, user, kernel, pss, swap_pss=None):
    path.mkdir(exist_ok=True)
    # Include a false delimiter, a newline and a non-UTF-8 byte in comm.
    (path / "stat").write_bytes(b"12 (odd) S \xff\n)) R " + b"0 " * 10
                                + f"{user} {kernel} 88 99\n".encode())
    text = f"Pss_Anon: 100 kB\nPss: {pss} kB\nSwap: 8192 kB\n"
    if swap_pss is not None:
        text += f"SwapPss: {swap_pss} kB\n"
    (path / "smaps_rollup").write_text(text)


class IdleProcess(unittest.TestCase):
    def test_original_directory_and_endpoint_counters(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = Path(tmp) / "12"
            retired = Path(tmp) / "retired"
            fixture(proc, 11, 22, 4096, 0)

            def advance(seconds):
                self.assertEqual(seconds, 12)
                proc.rename(retired)
                fixture(proc, 999, 888, 777, 9999)  # same path, different process
                fixture(retired, 18, 25, 2048, 2048)

            with mock.patch("time.sleep", side_effect=advance), \
                    mock.patch("time.monotonic_ns", side_effect=[950, 1050, 1450, 1550]):
                result = sample(proc, 12)
        self.assertEqual(result["elapsed_ns"], 500)
        self.assertEqual(result["elapsed_ns_bounds"], [400, 600])
        self.assertEqual(result["user_ticks"], [11, 18])
        self.assertEqual(result["system_ticks"], [22, 25])
        self.assertEqual(result["pss_kib"], [4096, 2048])
        # Lower resident PSS can coincide with pages moving into swap.
        self.assertEqual(result["swap_pss_kib"], [0, 2048])
        self.assertEqual(result["cpu_seconds"], 10 / os.sysconf("SC_CLK_TCK"))

    def test_interval_bounds_when_read_returns_after_counter_capture(self):
        # Model a long scheduling delay immediately after the second stat read.
        # Record when the *actual fixture bytes* were read separately from the
        # observer clock at return; do not sleep or load the system.
        with tempfile.TemporaryDirectory() as tmp:
            proc = Path(tmp) / "12"
            fixture(proc, 1, 2, 1024)
            now, captures = [0], []

            class DelayedStat:
                def __init__(self, f):
                    self.f = f

                def __enter__(self):
                    self.f.__enter__()
                    return self

                def __exit__(self, *args):
                    return self.f.__exit__(*args)

                def read(self):
                    result = self.f.read()
                    captures.append(now[0])
                    if len(captures) == 2:
                        now[0] += 200_000_000
                    return result

            def advance(_):
                now[0] += 100_000_000
                fixture(proc, 7, 6, 1024)

            real_open = open

            def delay_stat(name, *args, **kwargs):
                f = real_open(name, *args, **kwargs)
                return DelayedStat(f) if name == "stat" else f

            clock = mock.Mock(wraps=time)
            clock.monotonic_ns.side_effect = lambda: now[0]
            clock.sleep.side_effect = advance
            with mock.patch.dict(sample.__globals__, {"time": clock}), \
                    mock.patch("builtins.open", side_effect=delay_stat):
                result = sample(proc, 0.1)

        interval = captures[1] - captures[0]
        self.assertEqual(interval, 100_000_000)
        first, last = result["elapsed_ns_bounds"]
        self.assertEqual([first, last], [100_000_000, 300_000_000])
        self.assertLessEqual(first, interval)
        self.assertGreaterEqual(last, interval)
        self.assertEqual(result["elapsed_ns"], 200_000_000)
        self.assertEqual(result["cpu_seconds"], 10 / os.sysconf("SC_CLK_TCK"))

    def test_missing_swap_pss_is_unknown_not_zero_or_unproportional_swap(self):
        for before, after in ((None, 0), (0, None), (None, None)):
            with self.subTest(before=before, after=after), tempfile.TemporaryDirectory() as tmp:
                proc = Path(tmp) / "12"
                fixture(proc, 1, 2, 1024, before)

                def advance(_):
                    fixture(proc, 2, 3, 1024, after)

                with mock.patch("time.sleep", side_effect=advance):
                    result = sample(proc, 0.1)
                self.assertEqual(result["pss_kib"], [1024, 1024])
                self.assertEqual(result["swap_pss_kib"], [before, after])
                # JSON keeps missing measurements distinct from genuine zero.
                self.assertEqual(json.loads(json.dumps(result))["swap_pss_kib"], [before, after])

    def test_swap_pss_requires_no_extra_rollup_open_or_polling(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = Path(tmp) / "12"
            fixture(proc, 1, 2, 1024, 256)
            with mock.patch("builtins.open", wraps=open) as reads, \
                    mock.patch("time.sleep") as sleep:
                result = sample(proc, 0.1)
            self.assertEqual(result["swap_pss_kib"], [256, 256])
            self.assertEqual([call.args[0] for call in reads.call_args_list],
                             ["smaps_rollup", "stat", "stat", "smaps_rollup"])
            sleep.assert_called_once_with(0.1)

    def test_malformed_swap_pss_cannot_yield_a_measurement(self):
        for malformed in ("SwapPss: 1 MB", "SwapPss: nope kB", "SwapPss: -1 kB", "SwapPss:"):
            with self.subTest(malformed=malformed), tempfile.TemporaryDirectory() as tmp:
                proc = Path(tmp) / "12"
                fixture(proc, 1, 2, 1024)
                with (proc / "smaps_rollup").open("a") as f:
                    f.write(malformed + "\n")
                with self.assertRaises(ValueError):
                    sample(proc, 0.1)

    def test_missing_final_pss_is_not_zero(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = Path(tmp)
            fixture(proc, 1, 2, 1024)
            with mock.patch("time.sleep", side_effect=lambda _: (proc / "smaps_rollup").write_text("")):
                with self.assertRaisesRegex(ValueError, "no Pss"):
                    sample(proc, 0.1)

    @unittest.skipUnless(Path("/proc/self/smaps_rollup").is_file(), "needs Linux smaps_rollup")
    def test_exit_between_real_snapshots(self):
        target = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(15)"])
        try:
            def retire(_):
                target.terminate()
                target.wait(timeout=5)

            # Mock only the sampler's clock. Timed subprocess.wait() uses the
            # real time.sleep() internally when a child has not yet exited.
            clock = mock.Mock(wraps=time)
            clock.sleep.side_effect = retire
            with mock.patch.dict(sample.__globals__, {"time": clock}):
                with self.assertRaises(OSError):
                    sample(f"/proc/{target.pid}", 1)
            clock.sleep.assert_called_once_with(1)
            self.assertIsNotNone(target.returncode)  # the first snapshot succeeded
        finally:
            target.kill()
            target.wait()

    @unittest.skipUnless(Path("/proc/self/smaps_rollup").is_file(), "needs Linux smaps_rollup")
    def test_cli_on_a_real_pid(self):
        # exec keeps the PID; only the sampler's own /proc entries are accessed.
        wrapper = 'import os, sys; os.execv(sys.argv[1], [sys.argv[1], str(os.getpid()), "--seconds", ".02"])'
        run = subprocess.run([sys.executable, "-c", wrapper, str(TOOL)], check=True,
                             capture_output=True, text=True, timeout=10)
        data = json.loads(run.stdout)
        self.assertGreater(data["pid"], 0)
        short, long = data["elapsed_ns_bounds"]
        self.assertGreaterEqual(short, 20_000_000)
        self.assertLessEqual(short, data["elapsed_ns"])
        self.assertLessEqual(data["elapsed_ns"], long)
        self.assertEqual(data["ticks_per_second"], os.sysconf("SC_CLK_TCK"))
        self.assertTrue(all(n > 0 for n in data["pss_kib"]))
        # Check actual kernel availability using only this test process's procfs.
        has_swap_pss = any(line.startswith(b"SwapPss:")
                           for line in Path("/proc/self/smaps_rollup").read_bytes().splitlines())
        if has_swap_pss:
            self.assertTrue(all(isinstance(n, int) and n >= 0 for n in data["swap_pss_kib"]))
        else:
            self.assertEqual(data["swap_pss_kib"], [None, None])
        for key in ("user_ticks", "system_ticks"):
            self.assertGreaterEqual(data[key][1], data[key][0])

    def test_cli_errors_emit_no_sample(self):
        for args in (["2147483647", "--seconds", ".01"], ["0"], ["1", "--seconds", "nan"]):
            with self.subTest(args=args):
                run = subprocess.run([str(TOOL), *args], capture_output=True, timeout=5)
                self.assertNotEqual(run.returncode, 0)
                self.assertEqual(run.stdout, b"")
                self.assertTrue(run.stderr)


if __name__ == "__main__":
    unittest.main()
