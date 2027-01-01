# Reproducible performance measurements

## Measure a desktop process at idle

`idle-process` takes two readings of a Linux process's CPU time, proportional
resident memory (PSS), and proportional logical swap where reported. It sleeps
between readings. It is a manual test: nothing is installed or left running. Use the same script on the base and candidate,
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
  `ticks_per_second`. `elapsed_ns_bounds` gives the shortest and longest
  possible monotonic intervals in nanoseconds, bracketing the two counter
  reads; `elapsed_ns` is their midpoint. A scheduling delay during one
  read can widen the bounds, so neither is an exact kernel sample timestamp.
  Use the same sampler version and note wide bounds when comparing CPU rates.
  CPU time may exceed wall time for multithreaded work.
- `pss_kib` gives **before, after** resident readings in KiB, counting
  shared pages proportionately. A lower PSS can coincide with pages moving
  to swap rather than an application using less memory.
- `swap_pss_kib` gives **before, after** proportional logical swapped pages
  in KiB from `SwapPss` in the same rollup. An unavailable field is `null`,
  not zero. It excludes swapped pages of underlying shared-memory objects
  counted by `Swap`, and is neither compressed RAM use nor disk I/O. Do not
  treat the sum as the application's complete allocation or use it to infer
  which compression backend was used. Neither reading measures peak usage.
  Both fields come from the same two page-table walks, outside the CPU
  interval. If the process exits, a required field is missing, or a reported
  value is invalid, the command fails without a partial JSON line. See the
  [kernel procfs guide](https://docs.kernel.org/6.18/filesystems/proc.html).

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

## Report a comparison

Use one copy of this summary per workload and condition, alongside the raw
numeric samples. Record both commits or ISO checksums and the test procedure:

- Physical: make/model, CPU, RAM, storage, GPU and renderer/driver; or VM:
  host, QEMU/accelerator, vCPU/RAM allocation and virtual graphics. Do not use
  VM results as physical GPU or laptop performance.
- Live/installed session, display resolution/refresh, AC/battery and power
  mode as reported by Settings > Power (if shown), cooling conditions,
  background work and monitor visibility. A Quick Settings switch alone does
  not confirm the selected mode. Mark absent, mixed/default (if known), or
  unknown separately from Balanced. A mode is a preference, not a clock speed.
  Record differences rather than changing CPU/GPU policies or thermal limits.

| Measurement (where applicable) | Base | Candidate |
| --- | --- | --- |
| Trials: completed / failed / skipped, total elapsed | | |
| [Idle process](#measure-a-desktop-process-at-idle): CPU s / actual interval, resident PSS and SwapPss KiB before / after | | |
| [Desktop responsiveness](../../docs/desktop.md#comparing-responsiveness): first open, warm idle/loaded median and slowest, stalls; CPU % and RAM/swap where observed | | |
| [Graphics](../../docs/desktop.md#checking-graphics-performance): probe renderer/driver (not utilization), actual decoder (incl. fallback), output drops, user + system CPU s | | |
| Reported CPU frequency and temperature (GHz, °C, when shown; idle / loaded) | | |
| [VM boot](../../docs/building.md#compare-guest-resource-sizes): launch-to-serial-prompt and complete test elapsed separately | | |
| [Build-order planning](#measure-build-order-planning): graph size/edges, wall and CPU time | | |

Use paired conditions, report each sample count and failures, and use the
median and range for small samples. Only calculate p95 from enough comparable
trials and state the method; five trials or repeated touches within one
synthetic worker do not establish desktop p95. Mark unavailable or untested
values, not zero. Actual workload completion matters more than utilization.
For optional disposable-guest memory-policy experiments, distinguish configured
compression from evidence that the backend actually stored pages. Logical swap
occupancy is not compressed RAM allocation; report observed backend use and its
RAM cost separately, or mark unavailable. Without observed use, do not attribute
a timing difference to compression.
Share only relevant redacted measurements, never personal files or full logs.

### Optional: check one GPU client's engine time

On physical hardware, a driver may expose
[DRM client counters](https://docs.kernel.org/6.18/gpu/drm-usage-stats.html).
During the same playback or rendering test, set `pid` to the still-running
player or worker **you started**. As that user, list just its candidate DRM
descriptor numbers, not the other files it has open:

```sh
for entry in /proc/"$pid"/fd/[0-9]*; do
    case "$(readlink "$entry")" in /dev/dri/*) printf '%s\n' "${entry##*/}";; esac
done
```

Set `fd` to **one** listed number. While the same workload and client remain
open, take two readings. Stop if unavailable; do not change permissions.

```sh
engine_sample() {
    read -r up _ < /proc/uptime || return 1
    printf 'uptime before (s): %s\n' "$up"
    awk '/^drm-(driver|pdev|client-id|engine-[^:[:space:]]+):/ { print }' "$1" || return 1
    read -r up _ < /proc/uptime || return 1
    printf 'uptime after (s): %s\n' "$up"
}
file="/proc/$pid/fdinfo/$fd"
engine_sample "$file" && sleep 5 && engine_sample "$file"
```

Match `drm-driver`, `drm-client-id` and `drm-pdev` (when present) across
readings. For a matching `drm-engine-*` field in **ns**, report the increase
and the observed uptime window, not an assumed exact five seconds. For
example, an [i915](https://docs.kernel.org/6.18/gpu/i915.html#i915-drm-client-usage-stats-implementation)
`video` increase of 120,000,000 ns is 120 ms of video-engine work for this
client; it does not identify the decoder. `drm-engine-capacity-*` is an engine
count, not time. Do not add unlike engines or count duplicate/shared file
descriptors as separate clients.

Drivers with only cycle counters do not supply this nanosecond comparison.
Mark a missing time or identity, a closed/reopened client, or a decreasing
counter inconclusive (it can temporarily fall before catching up). A client
can be shared, or the app can use other clients. A zero delta is not proof
that the whole GPU was idle. This is busy time, not clock rate, frame time
or device-wide utilization. Compare actual work, frames, decoder and CPU cost
first; share the redacted result, not a full descriptor listing.
