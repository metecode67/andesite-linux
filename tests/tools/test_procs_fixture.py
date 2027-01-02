#!/usr/bin/env python3
"""Exercise src/shell/apps/procs.c against a synthetic /proc and /sys tree."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
APPS = TOP / "src/shell/apps"
PROCS = APPS / "procs.c"

HARNESS = r"""
#include "procs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_proc(Proc *p)
{
    if (!p) {
        puts("NULL");
        return;
    }
    printf("%d\t%d\t%u\t%c\t%d\t%llu\t%llu\t%llu\t%s\t%s\n",
           p->pid, p->ppid, p->uid, p->state, p->kernel,
           (unsigned long long)p->ticks, (unsigned long long)p->start,
           (unsigned long long)p->memory, p->name, p->command);
}

static void print_machine(const Machine *m)
{
    printf("%u\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu"
           "\t%.6f\t%.6f\t%.6f\t%.6f",
           m->cpus, (unsigned long long)m->all_busy, (unsigned long long)m->all_total,
           (unsigned long long)m->mem_total, (unsigned long long)m->mem_available,
           (unsigned long long)m->swap_total, (unsigned long long)m->swap_free,
           (unsigned long long)m->disk_read, (unsigned long long)m->disk_written,
           (unsigned long long)m->net_received, (unsigned long long)m->net_sent,
           m->uptime, m->load, m->temperature, m->mhz);
    for (guint i = 0; i < m->cpus; i++)
        printf("\t%llu\t%llu", (unsigned long long)m->busy[i], (unsigned long long)m->total[i]);
    puts("");
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "proc")) {
        Proc *p = proc_read(atoi(argv[2]));
        print_proc(p);
        if (p)
            proc_free(p);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "machine")) {
        Machine m;
        machine_read(&m);
        print_machine(&m);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "procs")) {
        g_autoptr(GPtrArray) all = procs_read();
        printf("%u\n", all->len);
        for (guint i = 0; i < all->len; i++)
            print_proc(all->pdata[i]);
        return 0;
    }
    return 2;
}
"""


def pkg_config_flags():
    pkg = shutil.which("pkg-config") or shutil.which("pkgconf")
    cc = shlex.split(os.environ.get("CC", "cc"))
    if not pkg or not cc or not shutil.which(cc[0]):
        raise unittest.SkipTest("needs a C compiler and pkg-config with glib-2.0")
    result = subprocess.run([pkg, "--cflags", "--libs", "glib-2.0"],
                            capture_output=True, text=True, timeout=10)
    if result.returncode:
        raise unittest.SkipTest("glib-2.0 development files are not installed")
    return cc, shlex.split(result.stdout)


def proc_stat(pid, comm, state="S", ppid=7, utime=11, stime=22, start=500):
    """Build a /proc/PID/stat line with the fields the reader uses."""
    comm_bytes = comm if isinstance(comm, bytes) else comm.encode()
    values = {3: state, 4: str(ppid), 14: str(utime), 15: str(stime), 22: str(start)}
    fields = " ".join(values.get(i, "0") for i in range(3, 53))
    return str(pid).encode() + b" (" + comm_bytes + b") " + fields.encode() + b"\n"


@unittest.skipUnless(shutil.which(os.environ.get("CC", "cc")),
                     "needs a C compiler")
class ProcsFixture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc, cls.glib_flags = pkg_config_flags()
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-procs.")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.root = Path(cls.tmp.name)
        cls.fixture = cls.root / "fixture"
        (cls.root / "harness.c").write_text(HARNESS)
        cls.binary = cls.compile_source(PROCS.read_text(), "procs")

    @classmethod
    def transform_source(cls, source):
        escaped = str(cls.fixture).replace("\\", "\\\\").replace('"', '\\"')
        transformed = source.replace('"/proc', f'"{escaped}/proc').replace('"/sys', f'"{escaped}/sys')
        if transformed == source:
            raise AssertionError("procs.c has no /proc or /sys paths to redirect")
        return transformed

    @classmethod
    def compile_source(cls, source, name):
        source_path = cls.root / f"{name}.c"
        source_path.write_text(cls.transform_source(source))
        binary = cls.root / name
        result = subprocess.run(
            [*cls.cc, "-O2", "-Wall", "-Wextra", "-I", str(APPS), "-o", str(binary),
             str(cls.root / "harness.c"), str(source_path), *cls.glib_flags],
            capture_output=True, text=True, timeout=60)
        if result.returncode:
            raise AssertionError(f"cannot compile fixture:\n{result.stderr}")
        return binary

    def setUp(self):
        if self.fixture.exists():
            shutil.rmtree(self.fixture)
        (self.fixture / "proc").mkdir(parents=True)
        (self.fixture / "sys").mkdir(parents=True)

    def write(self, relative, content):
        path = self.fixture / relative.lstrip("/")
        path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            path.write_bytes(content)
        else:
            path.write_text(content)

    def run_output(self, binary, *args):
        result = subprocess.run([str(binary), *map(str, args)],
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout.rstrip("\n")

    def run_binary(self, binary, *args):
        output = self.run_output(binary, *args)
        if output == "NULL":
            return None
        return output.split("\t")

    def proc_fields(self, pid):
        out = self.run_binary(self.binary, "proc", pid)
        if out is None:
            return None
        keys = ("pid", "ppid", "uid", "state", "kernel", "ticks", "start", "memory", "name", "command")
        return dict(zip(keys, out))

    def test_proc_read_parses_stat_statm_cmdline_and_name(self):
        self.write("/proc/42/stat", proc_stat(42, "a b) c", state="S", ppid=7, utime=11, stime=22, start=500))
        self.write("/proc/42/statm", "100 10 4 1 0 50 0\n")
        self.write("/proc/42/cmdline", b"short\0--flag\nnext\0")
        uid = os.stat(self.fixture / "proc/42").st_uid
        proc = self.proc_fields(42)
        self.assertIsNotNone(proc)
        self.assertEqual(int(proc["pid"]), 42)
        self.assertEqual(int(proc["ppid"]), 7)
        self.assertEqual(int(proc["uid"]), uid)
        self.assertEqual(proc["state"], "S")
        self.assertEqual(proc["kernel"], "0")
        self.assertEqual(int(proc["ticks"]), 33)
        self.assertEqual(int(proc["start"]), 500)
        self.assertEqual(int(proc["memory"]), 6 * os.sysconf("SC_PAGE_SIZE"))
        self.assertEqual(proc["name"], "a b) c")
        self.assertEqual(proc["command"], "short --flag next")

        # A 15-byte comm is completed from the first argument's basename.
        full_name = "verylongprogramname"
        self.assertEqual(len(full_name[:15]), 15)
        self.write("/proc/43/stat", proc_stat(43, full_name[:15]))
        self.write("/proc/43/cmdline", f"/usr/bin/{full_name}\0--x\0".encode())
        proc = self.proc_fields(43)
        self.assertEqual(proc["name"], full_name)
        self.assertEqual(proc["command"], f"/usr/bin/{full_name} --x")
        self.assertEqual(int(proc["memory"]), 0)  # missing statm is not an error

        # Invalid UTF-8 is replaced rather than returned raw.
        self.write("/proc/44/stat", proc_stat(44, b"bad\xffname"))
        self.write("/proc/44/cmdline", b"bad\xffcmd\0")
        proc = self.proc_fields(44)
        self.assertIn("\ufffd", proc["name"])
        self.assertIn("\ufffd", proc["command"])

        # An empty cmdline marks a kernel thread when pid or ppid is 2.
        self.write("/proc/2/stat", proc_stat(2, "kthreadd", ppid=0))
        self.write("/proc/2/cmdline", b"")
        self.write("/proc/45/stat", proc_stat(45, "worker", ppid=2))
        self.write("/proc/45/cmdline", b"")
        self.write("/proc/46/stat", proc_stat(46, "plain", ppid=7))
        self.write("/proc/46/cmdline", b"")
        self.assertEqual(self.proc_fields(2)["command"], "[kthreadd]")
        self.assertEqual(self.proc_fields(2)["kernel"], "1")
        self.assertEqual(self.proc_fields(45)["command"], "[worker]")
        self.assertEqual(self.proc_fields(45)["kernel"], "1")
        self.assertEqual(self.proc_fields(46)["command"], "[plain]")
        self.assertEqual(self.proc_fields(46)["kernel"], "0")

    def test_proc_read_malformed_and_missing(self):
        self.assertIsNone(self.proc_fields(999))
        (self.fixture / "proc/47").mkdir(parents=True)
        self.assertIsNone(self.proc_fields(47))  # no stat file
        self.write("/proc/47/stat", "47 no parentheses here\n")
        self.assertIsNone(self.proc_fields(47))
        self.write("/proc/47/stat", "47 (short) S 7 1 2 3\n")
        self.assertIsNone(self.proc_fields(47))

    def test_procs_read_reads_only_numeric_process_directories(self):
        for pid in (101, 102):
            self.write(f"/proc/{pid}/stat", proc_stat(pid, f"proc{pid}"))
            self.write(f"/proc/{pid}/cmdline", f"proc{pid}\0-a\0".encode())
        (self.fixture / "proc/not-a-pid").mkdir()
        self.write("/proc/uptime", "1.0 2.0\n")
        lines = self.run_output(self.binary, "procs").splitlines()
        self.assertEqual(len(lines), 3)
        self.assertEqual(lines[0], "2")
        rows = sorted((line.split("\t") for line in lines[1:]), key=lambda row: int(row[0]))
        self.assertEqual([row[0] for row in rows], ["101", "102"])
        self.assertEqual([" ".join(row[8:]) for row in rows],
                         ["proc101 proc101 -a", "proc102 proc102 -a"])

    def test_machine_read_parses_proc_and_sys(self):
        self.write("/proc/stat",
                   "cpu  100 20 30 400 50 6 7 8 9 10\n"
                   "cpu0 10 2 3 40 5 1 1 1 0 0\n"
                   "cpu1 20 4 6 80 10 2 2 2 0 0\n"
                   "cpu2 30 6 9 120 15 3 3 3 0 0\n"
                   "intr 1 2 3\n")
        self.write("/proc/meminfo",
                   "MemTotal:       1000 kB\nMemFree: 100 kB\nMemAvailable: 600 kB\n"
                   "SwapTotal: 200 kB\nSwapFree: 50 kB\n")
        self.write("/proc/diskstats",
                   "   8       0 sda 10 2 3 4 5 6 7 8\n"
                   "   8       1 sda1 1 2 100 4 5 6 200 8\n"
                   " 259       0 nvme0n1 1 0 10 0 2 0 20 0\n"
                   "   7       0 loop0 1 0 400 0 2 0 800 0\n")
        self.write("/proc/net/dev",
                   "Inter-|   Receive                                                |  Transmit\n"
                   " face |bytes packets errs drop fifo frame compressed multicast|bytes packets errs drop fifo colls carrier compressed\n"
                   "    lo: 999 1 0 0 0 0 0 0 999 1 0 0 0 0 0 0\n"
                   "  eth0: 1000 2 3 4 5 6 7 8 2000 9 10 11 12 13 14 15\n"
                   " wlan0: 300 1 0 0 0 0 0 0 400 1 0 0 0 0 0 0\n")
        self.write("/proc/uptime", "123.45 67.89\n")
        self.write("/proc/loadavg", "0.50 0.25 0.10 1/100 1234\n")
        (self.fixture / "sys/block/sda/device").mkdir(parents=True)
        (self.fixture / "sys/block/nvme0n1/device").mkdir(parents=True)
        (self.fixture / "sys/class/net/eth0/device").mkdir(parents=True)
        (self.fixture / "sys/class/net/wlan0/device").mkdir(parents=True)
        self.write("/sys/class/hwmon/hwmon0/name", "acpitz\n")
        self.write("/sys/class/hwmon/hwmon0/temp1_input", "45000\n")
        self.write("/sys/class/hwmon/hwmon1/name", "coretemp\n")
        self.write("/sys/class/hwmon/hwmon1/temp1_input", "55000\n")
        self.write("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "2400000\n")

        out = self.run_binary(self.binary, "machine")
        values = out[:15]
        self.assertEqual(values[0], "3")
        self.assertEqual(values[1:3], ["171", "621"])
        self.assertEqual(values[3:11], [
            str(1000 * 1024), str(600 * 1024), str(200 * 1024), str(50 * 1024),
            str((3 + 10) * 512), str((7 + 20) * 512), "1300", "2400",
        ])
        self.assertEqual(values[11:], ["123.450000", "0.500000", "55.000000", "2400.000000"])
        self.assertEqual(out[15:], [
            "18", "63", "36", "126", "54", "189",
        ])

    def test_missing_proc_and_sys_are_safe_and_empty(self):
        result = self.run_binary(self.binary, "machine")
        self.assertEqual(result[0], "0")
        self.assertEqual(result[1:11], ["0"] * 10)
        self.assertEqual(self.run_binary(self.binary, "procs"), ["0"])
        self.assertIsNone(self.proc_fields(1))

    def test_mutated_parser_column_is_detected(self):
        source = PROCS.read_text()
        mutated = source.replace("guint64 busy = total - v[3] - v[4];",
                                 "guint64 busy = total - v[3];")
        self.assertNotEqual(source, mutated)
        binary = self.compile_source(mutated, "mutated")
        self.write("/proc/stat",
                   "cpu  100 20 30 400 50 6 7 8 9 10\n"
                   "cpu0 10 2 3 40 5 1 1 1 0 0\n")
        out = self.run_binary(binary, "machine")
        self.assertEqual(out[0], "1")
        self.assertEqual(out[1:3], ["221", "621"])  # 171 when iowait is excluded


if __name__ == "__main__":
    unittest.main()
