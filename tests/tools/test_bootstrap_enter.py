#!/usr/bin/env python3
"""Exercise the mount setup and chroot invocation of bootstrap/enter.

The test never creates namespaces, mounts anything or changes a system: unshare,
mount and chroot are stand-ins, and the target root is a temporary directory.
"""
import os
import shlex
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
ENTER = TOP / "bootstrap/enter"
DEVICES = ("null", "zero", "full", "random", "urandom", "tty")


class BootstrapEnter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-enter.")
        self.addCleanup(tmp.cleanup)
        self.top = Path(tmp.name)
        self.root = self.top / "root"
        (self.root / "usr/bin").mkdir(parents=True)
        self.bin = self.top / "bin"
        self.bin.mkdir()
        self.mounts_log = self.top / "mounts"
        self.chroot_log = self.top / "chroot"
        self.status_file = self.top / "status"
        self.stub("unshare", """
while [ "$#" -gt 0 ]; do
    case "$1" in
        --mount|--pid|--fork) shift ;;
        --propagation) shift 2 ;;
        *) break ;;
    esac
done
exec "$@"
""")
        self.stub("mount", """
{ printf '%s\\t' "$@"; printf '\\n'; } >> "$MOUNT_LOG"
""")
        log = shlex.quote(str(self.chroot_log))
        status = shlex.quote(str(self.status_file))
        self.stub("chroot", f"""
{{
    for a; do printf 'ARG\\t%s\\n' "$a"; done
    printf 'ENV\\tPATH=%s\\n' "${{PATH-}}"
    printf 'ENV\\tHOME=%s\\n' "${{HOME-}}"
    printf 'ENV\\tTERM=%s\\n' "${{TERM-}}"
    printf 'ENV\\tLC_ALL=%s\\n' "${{LC_ALL-}}"
    printf 'ENV\\tMAKEFLAGS=%s\\n' "${{MAKEFLAGS-}}"
    printf 'ENV\\tSOURCE_DATE_EPOCH=%s\\n' "${{SOURCE_DATE_EPOCH-}}"
    if [ "${{CFLAGS+x}}" = x ]; then printf 'ENV\\tCFLAGS=set\\n'; else printf 'ENV\\tCFLAGS=unset\\n'; fi
    if [ "${{LEAK_INTO_CHROOT+x}}" = x ]; then printf 'ENV\\tLEAK_INTO_CHROOT=set\\n'; else printf 'ENV\\tLEAK_INTO_CHROOT=unset\\n'; fi
}} >> {log}
status=0
if [ -f {status} ]; then IFS= read -r status < {status}; fi
exit "$status"
""")

    def stub(self, name, body):
        path = self.bin / name
        path.write_text("#!/bin/sh\nset -eu\n" + body.lstrip())
        path.chmod(0o755)

    def run_enter(self, *args, env=None):
        values = dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
                      MOUNT_LOG=str(self.mounts_log), TERM="xterm-256color",
                      MAKEFLAGS="-j3 -l2", SOURCE_DATE_EPOCH="1798243200",
                      CFLAGS="host-flag", LEAK_INTO_CHROOT="do-not-pass")
        if env:
            for key, value in env.items():
                if value is None:
                    values.pop(key, None)
                else:
                    values[key] = value
        return subprocess.run([str(ENTER), "--root", str(self.root), *args],
                              env=values, capture_output=True, text=True, timeout=15)

    def mounts(self):
        if not self.mounts_log.exists():
            return []
        return [line.rstrip("\t").split("\t") for line in self.mounts_log.read_text().splitlines()]

    def chroot_log_entries(self):
        if not self.chroot_log.exists():
            return []
        return [line.split("\t", 1) for line in self.chroot_log.read_text().splitlines()]

    def chroot_args(self):
        return [v for k, v in self.chroot_log_entries() if k == "ARG"]

    def chroot_env(self):
        out = {}
        for kind, value in self.chroot_log_entries():
            if kind == "ENV":
                name, _, val = value.partition("=")
                out[name] = val
        return out

    def mounted(self, mounts, kind, target):
        return [m for m in mounts if "-t" in m and m[m.index("-t") + 1] == kind
                and m[-1] == str(target)]

    def test_private_proc_dev_sys_tmp_shm_and_pts_mounts(self):
        p = self.run_enter("/bin/true")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        mounts = self.mounts()
        for name in ("proc", "dev", "sys", "tmp"):
            self.assertTrue((self.root / name).is_dir(), f"missing root/{name}")
        proc = self.mounted(mounts, "proc", self.root / "proc")
        self.assertEqual(proc, [["-t", "proc", "proc", str(self.root / "proc")]])
        dev = self.mounted(mounts, "tmpfs", self.root / "dev")
        self.assertEqual(len(dev), 1, mounts)
        self.assertIn("mode=755", " ".join(dev[0]))
        sysfs = self.mounted(mounts, "sysfs", self.root / "sys")
        self.assertEqual(len(sysfs), 1, mounts)
        self.assertIn("ro,nosuid,nodev,noexec", " ".join(sysfs[0]))
        tmp = self.mounted(mounts, "tmpfs", self.root / "tmp")
        self.assertEqual(len(tmp), 1, mounts)
        self.assertIn("mode=1777", " ".join(tmp[0]))
        for n in DEVICES:
            target = self.root / "dev" / n
            self.assertTrue(target.is_file() and not target.is_symlink(), target)
            self.assertIn(["--bind", f"/dev/{n}", str(target)], mounts)
        shm = self.mounted(mounts, "tmpfs", self.root / "dev/shm")
        self.assertEqual(len(shm), 1, mounts)
        self.assertIn("mode=1777", " ".join(shm[0]))
        pts = self.mounted(mounts, "devpts", self.root / "dev/pts")
        self.assertEqual(len(pts), 1, mounts)
        options = pts[0][pts[0].index("-o") + 1]
        self.assertEqual(options, "newinstance,ptmxmode=0666,mode=0620,gid=5")
        self.assertEqual((self.root / "dev/ptmx").readlink(), Path("pts/ptmx"))
        self.assertEqual((self.root / "dev/fd").readlink(), Path("/proc/self/fd"))
        self.assertEqual((self.root / "dev/stdin").readlink(), Path("fd/0"))
        self.assertEqual((self.root / "dev/stdout").readlink(), Path("fd/1"))
        self.assertEqual((self.root / "dev/stderr").readlink(), Path("fd/2"))

    def test_chroot_gets_command_and_clean_environment(self):
        p = self.run_enter("/bin/echo", "two words", "--flag")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(self.chroot_args(), [str(self.root), "/bin/echo", "two words", "--flag"])
        env = self.chroot_env()
        self.assertEqual(env, {
            "PATH": "/usr/bin",
            "HOME": "/root",
            "TERM": "xterm-256color",
            "LC_ALL": "C",
            "MAKEFLAGS": "-j3 -l2",
            "SOURCE_DATE_EPOCH": "1798243200",
            "CFLAGS": "unset",
            "LEAK_INTO_CHROOT": "unset",
        })

    def test_default_command_is_a_login_bash(self):
        p = self.run_enter()
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(self.chroot_args(), [str(self.root), "/usr/bin/bash", "-l"])

    def test_default_term_is_dumb_and_child_status_is_returned(self):
        self.status_file.write_text("7\n")
        p = self.run_enter("/bin/false", env={"TERM": None})
        self.assertEqual(p.returncode, 7, p.stdout + p.stderr)
        self.assertEqual(self.chroot_env()["TERM"], "dumb")

    def test_missing_or_invalid_root_is_rejected_before_mounting(self):
        missing = self.top / "missing"
        p = subprocess.run([str(ENTER), "--root", str(missing), "/bin/true"],
                           env=dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
                                    MOUNT_LOG=str(self.mounts_log)),
                           capture_output=True, text=True, timeout=15)
        self.assertEqual(p.returncode, 1)
        self.assertIn(f"enter: {missing} is not a root", p.stderr)
        self.assertEqual(self.mounts(), [])
        self.assertFalse(self.chroot_log.exists())

        p = subprocess.run([str(ENTER), "--root"], env=dict(
            os.environ, PATH=str(self.bin) + os.pathsep + os.environ["PATH"],
            MOUNT_LOG=str(self.mounts_log)), capture_output=True, text=True, timeout=15)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("enter: --root needs a directory", p.stderr)
        self.assertNotIn("unbound variable", p.stderr)
        self.assertEqual(self.mounts(), [])


if __name__ == "__main__":
    unittest.main()
