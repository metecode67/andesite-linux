# Memory-pressure lab (optional, in a disposable guest)

Use this lab to compare reclaim and swap policies before changing a default.
It changes only temporary state in the disposable guest, not the distro's
kernel, installer, services, defaults or packages. Saturating the CPU all the time is not a goal; the goal is
keeping applications responsive under contention while useful work completes.

## Prepare equal guests

Use the [QEMU setup in the build guide](building.md) with a fresh **installed**
Desktop guest for each run. Use only a private test disk and known ISO, with
no host shares, passed-through disks, personal data or credentials.
Add QEMU's `-smbios type=1,product=AndesitePerfLab` to each disposable VM launch.
The guest marker and explicit opt-in below are extra guards, not permission
to run on a physical machine, container or a VM in use.

Start with two vCPUs and 2 or 4 GiB RAM, then repeat with 8 vCPUs and 16 GiB.
Use the same image and package versions, virtualization/CPU model, disk model,
swapfile, power mode, host load and desktop workload within each comparison.
Install Python in the **test guest** beforehand if it is not present.
Do not change installed-system tuning just to make this test run.

At each boot record the exact ISO/checkout, guest memory/vCPU allocation,
`uname -r`, `/proc/cmdline`, `/proc/swaps`, `/proc/meminfo`,
`/sys/module/zswap/parameters/enabled` (if present), zram compression algorithm
and device sizes (if any), `/proc/sys/vm/swappiness`, and active block scheduler
from `/sys/block/*/queue/scheduler`. Redact any secrets in the command line;
do not log machine-ID or personal data.
The kernel recipe requests PSI and memory cgroups, plus zswap and modular zram.
The stock zswap option is not default-on in the pinned kernel configuration,
and the normal boot activates fstab swap, not an automatically created zram
device. Check actual runtime state rather than relying on recipe flags.

Each following code block is a separate Bash script for a root shell **inside
the disposable guest**. Save it as a scratch file there and run with
`ANDESITE_PERF_GUEST=yes bash SCRIPT`. The guards return `SKIP` for missing
prerequisites; any other error invalidates the guest trial.

## Compare one policy at a time

Use independent boots from equivalent test disk snapshots:

- Baseline: use the normal, active disk swap; verify there is no active zram.
  Pass `zswap.enabled=0` for this boot only and check the parameter reads `N`.
- Zswap: same disk swap, no active zram; pass `zswap.enabled=1` for this boot
  only and verify `Y`. Record the compressor and max pool percentage from
  `/sys/module/zswap/parameters/`. If unavailable, skip this comparison.
- Zram: start again with zswap off and the same disk swap at lower priority.
  The guarded script below adds a 256 MiB **logical** LZ4 zram device for this
  guest boot only. Do not combine zswap and zram in this comparison.

Do not disable existing swap, write into normal configuration files or run
`mkswap` on a physical device. Any preparation error invalidates the trial;
discard the guest instead of attempting repair. Reboot or discard each guest
after its trial; no zram administration is necessary outside the lab.

```bash
set -euo pipefail
skip() { printf 'SKIP: %s\n' "$*" >&2; exit 77; }
[[ ${ANDESITE_PERF_GUEST:-no} == yes && $(id -u) == 0 ]] || skip 'not opted in as guest root'
[[ $(cat /sys/class/dmi/id/product_name 2>/dev/null) == AndesitePerfLab ]] || skip 'wrong VM'

[[ $(cat /sys/module/zswap/parameters/enabled 2>/dev/null) == N ]] || skip 'zswap not confirmed off'
# Require existing lower-priority disk swap, and no active zram swap.
awk 'NR>1 {if ($1 ~ /^\/dev\/zram/ || $5 >=100) bad=1; else n++}
     END {exit !(n && !bad)}' /proc/swaps || skip 'unexpected swap devices or priorities'
modprobe zram
dev=$(zramctl --find --algorithm lz4 --size 256MiB)
[[ $dev =~ ^/dev/zram[0-9]+$ && -b $dev && -d /sys/block/${dev##*/} ]] || skip 'not a zram block device'
mkswap -- "$dev"
swapon --priority 100 -- "$dev"
cat /proc/swaps
```

## Run the bounded lab

First enable the memory controller for children of the guest's root cgroup.
This is lab setup only; it requires a usable cgroup v2 mount and the actual
memory controller. Do not edit dinit configuration to enable this experiment.

```bash
set -euo pipefail
skip() { printf 'SKIP: %s\n' "$*" >&2; exit 77; }
[[ ${ANDESITE_PERF_GUEST:-no} == yes && $(id -u) == 0 ]] || skip 'not opted in as guest root'
[[ $(cat /sys/class/dmi/id/product_name 2>/dev/null) == AndesitePerfLab ]] || skip 'wrong VM'

root=/sys/fs/cgroup
[[ $(stat -f -c %T "$root") == cgroup2fs ]] || skip 'no cgroup v2'
grep -qw memory "$root/cgroup.controllers" || skip 'no memory controller'
echo +memory > "$root/cgroup.subtree_control"
```

The next script allocates one private cgroup per run. It requires at least
768 MiB available RAM and 128 MiB free swap, and caps resident memory at
the smaller of 256 MiB or one quarter of available RAM (rounded down),
swap at 64 MiB and the anonymous mapping at the resident cap plus 16 MiB.
One worker, no subprocesses from the workload; its separate watchdog and
measurement shell live outside the cgroup. A 25-second timeout with a
two-second kill grace and the memory limits bound the test; any OOM or
nonzero worker status invalidates it. No writes to normal sysctl or storage
settings. The cleanup only kills tasks in, and removes, the new private group.

```bash
set -euo pipefail
skip() { printf 'SKIP: %s\n' "$*" >&2; exit 77; }
[[ ${ANDESITE_PERF_GUEST:-no} == yes && $(id -u) == 0 ]] || skip 'not opted in as guest root'
[[ $(cat /sys/class/dmi/id/product_name 2>/dev/null) == AndesitePerfLab ]] || skip 'wrong VM'

root=/sys/fs/cgroup
[[ $(stat -f -c %T "$root") == cgroup2fs ]] || skip 'no cgroup v2'
grep -qw memory "$root/cgroup.controllers" || skip 'no memory controller'
grep -qw memory "$root/cgroup.subtree_control" || skip 'delegate memory first'
command -v python3 >/dev/null || skip 'no Python'
avail=$(awk '/^MemAvailable:/ {print $2}' /proc/meminfo)
swap=$(awk '/^SwapFree:/ {print $2}' /proc/meminfo)
[[ $avail =~ ^[0-9]+$ && $swap =~ ^[0-9]+$ ]] || skip 'cannot read memory'
((avail >= 768 * 1024 && swap >= 128 * 1024)) || skip 'too little free memory or swap'
limit=$((avail / 4 / 1024))
((limit <= 256)) || limit=256
printf 'physical_limit_mib %s swap_limit_mib 64\n' "$limit"

cg=$(mktemp -d "$root/andesite-memory.XXXXXX")
cleanup() {
    # Only this invocation's private cgroup may be killed or removed.
    if [[ -f $cg/cgroup.kill ]] && grep -qx 'populated 1' "$cg/cgroup.events"; then
        echo 1 > "$cg/cgroup.kill"
    fi
    rmdir "$cg" || printf 'Could not remove lab cgroup; discard guest\n' >&2
}
trap cleanup EXIT
trap 'exit 130' INT TERM
for f in memory.max memory.swap.max memory.oom.group memory.events memory.stat memory.pressure io.pressure cgroup.kill; do
    [[ -f $cg/$f ]] || skip "missing $f"
done
echo $((limit * 1024 * 1024)) > "$cg/memory.max"
echo $((64 * 1024 * 1024)) > "$cg/memory.swap.max"
echo 1 > "$cg/memory.oom.group"

invalid() { printf 'INVALID trial: %s; do not continue\n' "$*" >&2; exit 1; }

snapshot() {
    # One reader: a failed open/read cannot be masked by a later successful awk.
    awk '
        function add(k,v) {
            if (k in value || v !~ /^[0-9]+$/) bad=1
            else {order[++n]=k; value[k]=v}
        }
        FILENAME==ARGV[1] || FILENAME==ARGV[2] {
            if ($1!="some" && $1!="full") next
            k=(FILENAME==ARGV[1] ? "memory." : "io.") $1
            count=0
            for (i=2;i<=NF;i++) if ($i ~ /^total=/) {add(k,substr($i,7)); count++}
            if (count!=1) bad=1
            next
        }
        FILENAME==ARGV[3] {if (NF!=2) bad=1; add("event." $1,$2); next}
        $1=="pgmajfault" {if (NF!=2) bad=1; add("stat.pgmajfault",$2)}
        END {
            split("memory.some memory.full io.some io.full event.low event.high event.max event.oom event.oom_kill stat.pgmajfault", required)
            for (i in required) if (!(required[i] in value)) bad=1
            if (bad) exit 1
            for (i=1;i<=n;i++) print order[i], value[order[i]]
        }' "$cg/memory.pressure" "$cg/io.pressure" "$cg/memory.events" "$cg/memory.stat"
}
delta() {
    printf '%s\n---\n%s\n' "$1" "$2" |
        awk '$0=="---" {after=1;next} !after {before[$1]=$2;next}
             {if (!($1 in before) || $2+0 < before[$1]+0) bad=1
              order[++n]=$1; last[$1]=$2}
             END {
                 for (k in before) if (!(k in last)) bad=1
                 if (bad) exit 1
                 for (i=1;i<=n;i++) {k=order[i]; print k, last[k]-before[k]}
             }'
}

before=$(snapshot) || invalid 'incomplete or invalid initial counters'
rc=0
# Join the cgroup before any allocation; timeout stays outside it.
timeout --kill-after=2s 25s bash -c \
    'echo "$$" > "$1/cgroup.procs" && exec python3 - "$2"' \
    bash "$cg" "$((limit + 16))" <<'PY' || rc=$?
import math, mmap, os, random, sys, time
size = int(sys.argv[1]) * 1024 * 1024
page = os.sysconf("SC_PAGE_SIZE")
rng = random.Random(1729)
# A deterministic mixture of repetitive, nonzero and high-entropy pages.
patterns = [(bytes(range(i + 1, i + 17)) * (page // 16 + 1))[:page]
            if i % 2 == 0 else rng.randbytes(page) for i in range(64)]
start = time.perf_counter_ns()
with mmap.mmap(-1, size, flags=mmap.MAP_PRIVATE | mmap.MAP_ANONYMOUS) as buf:
    for off in range(0, size, page):
        buf[off:off + page] = patterns[(off // page) % len(patterns)]
    samples = []
    check = 0
    for _ in range(20000):
        off = rng.randrange(size // page) * page
        t = time.perf_counter_ns()
        check ^= buf[off]
        samples.append(time.perf_counter_ns() - t)
    samples.sort()
    print("work_ms", (time.perf_counter_ns() - start) / 1e6,
          "touch_p95_ns", samples[math.ceil(.95 * len(samples))-1],
          "touch_p99_ns", samples[math.ceil(.99 * len(samples))-1],
          "check", check)
PY
after=$(snapshot) || invalid 'incomplete or invalid final counters'
changes=$(delta "$before" "$after") || invalid 'changed counter set or decreasing counter'
printf '%s\n' "$changes"
for f in memory.peak memory.swap.peak; do
    if [[ ! -e $cg/$f ]]; then printf '%s unavailable\n' "$f"; continue; fi
    peak=$(awk 'END {if (NR != 1 || $0 !~ /^[0-9]+$/) exit 1; print}' "$cg/$f") ||
        invalid "cannot read $f"
    printf '%s %s\n' "$f" "$peak"
done
((rc == 0)) || invalid "worker/timeout status $rc"
awk '$1 ~ /^event\.oom/ && $2+0 > 0 {exit 1}' <<<"$after" || invalid 'OOM event'
```

## Read the results

Collect at least five paired trials per variant/guest allocation, alternating
baseline and candidate boots. Use identical caps and pattern seed; if
`physical_limit_mib` changes, don't compare those trials. Stop if the guest
becomes unresponsive, a trial times out or reports an OOM; do not raise the
limits to force a passing result. Missing or malformed required counters,
counter resets, or a change in the available event keys invalidate the pair of
snapshots. A missing optional peak is unavailable, not zero. Only compare runs
that exited successfully; retain rejected trials and their reason in the report.

The worker reports elapsed milliseconds and p95/p99 of synthetic random page
accesses in nanoseconds. The pattern is chosen for a mix of compressible and
incompressible data, not to model browser memory. Memory and I/O `some`/`full`
PSI deltas are microseconds of cumulative stall in the lab cgroup,
`stat.pgmajfault` and `event.*` deltas are counts, and optional peak memory
and peak swap are bytes. A trial may finish without swapping much; report
that rather than claiming a compression benefit. Compare elapsed time and
tail latency as well as stalls and failures.

Separately measure input-to-visible-action latency in the desktop under
the same load (same scripted action and measurement method), idle CPU time,
application resident PSS and proportional swap (`SwapPss`, when available), and
time to complete a representative parallel task. A drop in resident PSS can mean
pages were swapped, not that an app needed less memory. Neither figure measures
compressed storage or disk traffic.
For disk comparison distinguish NVMe/SSD and rotational devices and record
the scheduler. A per-cgroup memory lab is not a device throughput test, nor
a physical machine or GPU benchmark. Keep tuning experiments opt-in until
repeated evidence supports a default that also works on other hardware.

Kernel references: [PSI](https://docs.kernel.org/accounting/psi.html),
[cgroup v2](https://docs.kernel.org/admin-guide/cgroup-v2.html),
[zswap](https://docs.kernel.org/admin-guide/mm/zswap.html),
and [zram](https://docs.kernel.org/admin-guide/blockdev/zram.html).
