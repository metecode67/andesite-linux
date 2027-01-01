# Reproducible performance measurements

## Measure a desktop process at idle

`idle-process` reads a Linux process's CPU time and proportional resident
memory (PSS) twice, sleeping between readings. It is a manual test: nothing
is installed or left running. Use the same script on the base and candidate,
in the **tested session** (not on the QEMU host). It needs Python 3 and access
to that process's `stat` and `smaps_rollup` under `/proc`; don't run as root
or change access controls to obtain a sample.

```sh
pgrep -u "$(id -u)" -x andesite-shell
# Replace 1234 with the PID from the session under test.
tests/perf/idle-process 1234 --seconds 120
```

Each successful invocation prints one JSON line:

- `user_ticks` and `system_ticks` are **before, after** counters for the
  process and its threads, not child processes or the whole desktop.
  `ticks_per_second` gives the CPU clock-tick unit; a zero delta means no
  *measurable* CPU time, not proof that there were no wakeups.
- `cpu_seconds` is the sum of the two tick deltas divided by
  `ticks_per_second`. `elapsed_ns` is the actual monotonic wall interval;
  CPU time may exceed wall time for multithreaded work.
- `pss_kib` gives **before, after** readings in KiB, counting shared pages
  proportionately. Neither reading measures peak memory. Reading page tables
  has a cost: the script does this only twice, outside the CPU interval.
  If the process exits or PSS cannot be read, the command fails without a
  partial JSON line. See the [kernel procfs guide](https://docs.kernel.org/filesystems/proc.html).

Record both commits, the machine and session, visible windows and background
apps. Close activity monitors for the idle test, wait the same settling time,
then leave the system alone for each sample. Alternate builds and keep the
raw lines from at least five trials per condition; summarize with the median
and range. Separate first-after-boot observations from ones after opening and
closing an app. A guest reboot alone does not clear the host cache.

For an emulated baseline, [image/run](../../image/run) defaults to two vCPUs
and 3 GiB. Keep host, QEMU, accelerator and devices fixed. These counters
cannot establish input latency, frame pacing or GPU usage. Measure the same
visible interaction separately, and repeat on the *physical* target before
claiming an improvement on an older Intel GPU; see [desktop graphics](../../docs/desktop.md#graphics-cards).

## Measure build-order planning

The optional dependency-order benchmark exercises the actual `tools/buildall`
ordering function against generated acyclic graphs:

```sh
python3 -B tests/perf/bench_build_order.py
```

It uses only Python's standard library and needs no build cache, root,
network, package installation, or hardware profiling tools. Each workload
is warmed up once and timed five times. Smaller (128), medium (512), and
larger (1024) graphs include both long dependency chains and eight-wide
layers. These deliberately stress graph ordering, not recipe parsing, disk
I/O, package compilation or the desktop.

JSON output lists each sample and the median wall-clock and process-CPU
time in nanoseconds, along with node and edge counts. Every sample must
preserve its original dependency edges and place dependencies before their
dependents. To reduce work on slower hardware, use `--size 128 --samples 3`.

For before/after comparisons run the same script (schema, graph sizes, and
sample count), Python version, and machine on both commits; repeat if the
samples fluctuate. Record the command and commit with the results. CPU
time can help distinguish computation from scheduling delays, but wall
time still matters for a person waiting on the planner. Neither is a
measurement of physical desktop responsiveness or boot speed.

There is no timing pass/fail limit: CI tests correctness, not the speed
of whichever shared runner was assigned.
