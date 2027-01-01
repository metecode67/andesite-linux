#!/usr/bin/env python3
"""Run the start scripts of the early boot below a temporary root, with stand-ins."""
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import unittest


INIT = Path(__file__).resolve().parents[2] / "packages/andesite-init"
# The directories the scripts name; /dev/null and the like stay what they are.
ABSOLUTE = re.compile(r"(?<![\w$}.])/(usr/lib|run|etc|proc|sys|var|dev(?!/null|/zero|/urandom))(?![\w.])")


class BootScripts(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-boot.")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.bin = self.root / "stubs"
        self.log = self.root / "processes"
        for d in ("stubs", "dev", "run", "etc", "proc", "sys", "usr/lib/andesite/boot", "usr/lib/tmpfiles.d"):
            (self.root / d).mkdir(parents=True)
        for script in (INIT / "scripts").iterdir():
            self.install(script, f"usr/lib/andesite/boot/{script.name}")
        self.install(INIT / "tmpfiles", "usr/lib/andesite/tmpfiles")
        (self.root / "proc/cmdline").write_text("root=/dev/sda2 quiet splash\n")

    def install(self, source, target):
        path = self.root / target
        path.write_text(ABSOLUTE.sub(lambda m: f"{self.root}/{m[1]}", source.read_text()))
        path.chmod(0o755)

    def stub(self, name, body):
        path = self.bin / name
        path.write_text(f"#!/bin/sh\n{body}\n")
        path.chmod(0o755)

    def run_script(self, script, *args):
        r = subprocess.run(["sh", self.root / "usr/lib/andesite" / script, *args], text=True, capture_output=True,
                           env=dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}"), timeout=20)
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        return r

    def mode(self, path):
        return stat.S_IMODE((self.root / path).stat().st_mode)

    def test_nodes_of_unloaded_modules_keep_what_udevd_gave_them(self):
        self.stub("mount", ":")
        self.stub("mountpoint", ":")
        self.stub("uname", "echo 6.18")
        self.stub("mknod", '[ "$1" = -m ]; : >"$3"; chmod "$2" "$3"')
        nodes = self.root / "nodes"
        nodes.write_text(f"c! {self.root}/dev/fuse 0600 - - - 10:229\nd {self.root}/dev/net 0755 - - -\n"
                         f"c! {self.root}/dev/net/tun 0600 - - - 10:200\n")
        self.stub("kmod", f'for o; do :; done; cp {nodes} "${{o#--output=}}"')
        modules = self.root / "usr/lib/modules/6.18"
        modules.mkdir(parents=True)
        (modules / "modules.devname").touch()

        # udevd needs nothing but early-fs, and looks for the nodes when it starts.
        udevd = (INIT.parent / "eudev/udevd").read_text()
        self.assertEqual(re.findall(r"^(?:depends|waits)\S*: (\S+)", udevd, re.M), ["early-fs"])
        self.run_script("boot/early-fs", "start")
        for node in ("dev/fuse", "dev/net/tun"):
            self.assertEqual(self.mode(node), 0o600)
            (self.root / node).chmod(0o666)

        self.run_script("boot/modules", "start")
        self.run_script("tmpfiles")
        for node in ("dev/fuse", "dev/net/tun"):
            self.assertEqual(self.mode(node), 0o666)

    def test_modules_config_priority_and_cmdline(self):
        for directory in ("usr/lib", "run", "etc"):
            (self.root / directory / "modules-load.d").mkdir()
        for directory, name, text in (
            ("usr/lib", "10-local.conf", "vendor-local"),
            ("run", "10-local.conf", "runtime-local"),
            ("etc", "10-local.conf", "local # comment"),
            ("usr/lib", "20-runtime.conf", "vendor-runtime"),
            ("run", "20-runtime.conf", "runtime"),
            ("usr/lib", "30-vendor.conf", "vendor"),
        ):
            (self.root / directory / "modules-load.d" / name).write_text(text + "\n")
        self.stub("modprobe", f'echo "$*" >>{self.log}')
        cmdline = self.root / "proc/cmdline"
        cmdline.write_text("root=/dev/sda2 modules-load=extra-one,extra-two\n")
        self.run_script("boot/modules")
        self.assertEqual(self.log.read_text().splitlines(),
                         ["-b local", "-b runtime", "-b vendor", "-b extra-one", "-b extra-two"])

        # nomodules prevents explicit loads from both configuration and cmdline.
        self.log.unlink()
        cmdline.write_text("root=/dev/sda2 nomodules modules-load=extra-one,extra-two\n")
        self.run_script("boot/modules")
        self.assertFalse(self.log.exists())

    def test_sysctl_filename_order_and_legacy_file(self):
        for directory in ("usr/lib", "run", "etc"):
            (self.root / directory / "sysctl.d").mkdir()
        kernel = self.root / "proc/sys/kernel"
        kernel.mkdir(parents=True)
        for name in ("demo", "order_demo"):
            (kernel / name).touch()
        (self.root / "etc/sysctl.d/10-first.conf").write_text(
            "kernel.demo = early\nkernel.order_demo = early\n")
        (self.root / "usr/lib/sysctl.d/90-last.conf").write_text(
            "kernel.demo = late\nkernel.order_demo = late\n")
        (self.root / "etc/sysctl.conf").write_text("kernel.demo = legacy\n")
        self.run_script("boot/sysctl")
        self.assertEqual((kernel / "demo").read_text(), "legacy\n")
        self.assertEqual((kernel / "order_demo").read_text(), "late\n")

    def test_sysctl_writes_stay_in_the_shell_and_keep_error_scope(self):
        config = self.root / "usr/lib/sysctl.d"
        config.mkdir()
        kernel = self.root / "proc/sys/kernel"
        kernel.mkdir(parents=True)
        for name in ("value", "with.dot", "after"):
            (kernel / name).touch()
        # Opening a directory for writing fails even for a privileged caller;
        # no writes target the host /proc.
        (kernel / "required").mkdir()
        (kernel / "quiet").mkdir()
        (config / "50-test.conf").write_text(
            "kernel.value = fixture-first two words\n"
            "kernel.required = fixture-required\n"
            "-kernel.quiet = fixture-quiet\n"
            "kernel.missing = fixture-missing\n"
            "kernel/with.dot = fixture-slash\n"
            "kernel.after = fixture-last\n")
        script = self.root / "usr/lib/andesite/boot/sysctl"
        env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}")
        for shell in (["sh"], ["bash", "--posix"]):
            with self.subTest(shell=shell[0]):
                if shell[0] == "bash":
                    # Andesite uses Bash as /bin/sh. Instrument only the
                    # fixture's echo builtin so the actual write path can
                    # prove its PID; other boot-script subprocesses are fine.
                    lib = self.root / "usr/lib/andesite/boot/lib"
                    with lib.open("a") as f:
                        f.write(f"""
printf '%s\n' "$BASHPID" >'{self.root / 'parent-pid'}'
echo() {{
    case "$1" in fixture-*) printf '%s\n' "$BASHPID" >>'{self.log}' ;; esac
    builtin echo "$@"
}}
""")
                r = subprocess.run([*shell, script], text=True, capture_output=True,
                                   env=env, timeout=20)
                self.assertEqual((r.returncode, r.stdout, r.stderr),
                                 (0, "", "cannot set kernel.required to fixture-required\n"))
                self.assertEqual((kernel / "value").read_text(), "fixture-first two words\n")
                self.assertEqual((kernel / "with.dot").read_text(), "fixture-slash\n")
                self.assertEqual((kernel / "after").read_text(), "fixture-last\n")
                self.assertFalse((kernel / "missing").exists())
                if shell[0] == "bash":
                    parent = (self.root / "parent-pid").read_text().strip()
                    self.assertEqual(self.log.read_text().splitlines(), [parent] * 3)

    def test_tmpfiles_starts_few_processes(self):
        for name in ("cat", "chmod", "chown", "mkdir", "sed", "tr"):
            self.stub(name, f'echo {name} >>{self.log}; exec {shutil.which(name)} "$@"')
        lines = [f"d {self.root}/run/dir{n} {mode} {owner} -"
                 for n, (mode, owner) in enumerate([("1777", "root root"), ("0750", "- -"), ("-", "root -")])]
        lines += [f"d! {self.root}/run/dir3 ~0700 :root root -", f"f {self.root}/run/file 0640 root root - two\\nlines"]
        (self.root / "usr/lib/tmpfiles.d/test.conf").write_text("\n".join(lines) + "\n")
        self.run_script("tmpfiles")
        self.assertEqual([self.mode(f"run/dir{n}") for n in range(4)], [0o1777, 0o750, 0o755, 0o700])
        self.assertEqual(self.mode("run/file"), 0o640)
        self.assertEqual((self.root / "run/file").read_text(), "two\nlines")
        # The login screen waits for this. It used to be eight processes for a line.
        self.assertEqual(self.log.read_text().split(), ["mkdir"] * 4 + ["chmod"])

    def test_login_screen_waits_only_for_what_it_needs(self):
        """Any other service may take its time, or hang until dinit gives up on it after a minute."""
        top = INIT.parents[1]
        files = {f.name: f for f in (INIT / "services").iterdir()}
        files.update({name: top / path for name, path in {
            "andesited": "src/shell/daemon/andesited.dinit.in", "dbus": "packages/dbus/dbus",
            "dbus-machine-id": "packages/dbus/dbus-machine-id",
            "dhcpcd": "packages/dhcpcd/dhcpcd.service", "greeter": "src/shell/greeter/greeter.service",
            "iwd": "packages/iwd/iwd.service", "seatd": "packages/seatd/seatd.service",
            "splash": "packages/andesite-splash/splash", "syslogd": "packages/sysklogd/syslogd",
            "udevd": "packages/eudev/udevd"}.items()})
        waits, todo = set(), ["greeter"]
        while todo:
            found = re.findall(r"^(?:depends-on|depends-ms|waits-for|after)\s*[:=]\s*(\S+)", files[todo.pop()].read_text(), re.M)
            todo += set(found) - waits
            waits |= set(found)
        early = set((INIT / "services/sysinit").read_text().split()) & set(files)
        self.assertEqual(waits - early, {"sysinit", "early-fs", "root-fs", "udevd", "udev-coldplug", "splash", "dbus",
                                         "dbus-machine-id", "seatd", "andesited",
                                         # andesited comes after these; dinit only starts them.
                                         "dhcpcd", "iwd"})
        # Decides about the automatic login of the live system, which the login screen reads.
        self.assertIn("before: greeter\n", (top / "image/live/usr/lib/dinit.d/live-setup").read_text())

    def test_getty_sleeps_until_the_graphical_login_ends(self):
        (self.root / "etc/dinit.d/login.d").mkdir(parents=True)
        (self.root / "etc/dinit.d/login.d/greeter").symlink_to("/usr/lib/dinit.d/greeter")
        (self.root / "dev/tty1").symlink_to("/dev/null")
        # Like the real one, it goes on after "started" and is ended by its own command
        # after "stopped". The greeter starts late, and is restarted once before it stops for good.
        self.stub("dinit-monitor", f"echo monitor >>{self.log}\n"
                  "started= stopped= command=\nwhile [ $# -gt 1 ]; do\n"
                  "case $1 in --str-started) started=$2; shift ;; --str-stopped) stopped=$2; shift ;;\n"
                  "--command) command=$2; shift ;; esac; shift; done\n"
                  "${command%%%s*}$started${command#*%s} && sleep 0.3\n"
                  "${command%%%s*}$stopped${command#*%s}; sleep 10")
        self.stub("dinitctl", f'echo "$*" >>{self.log}; [ $1 = is-started ] || exit 1\n'
                  f'case $(grep -c monitor {self.log}) in 0) [ "$(grep -c is-started {self.log})" = 2 ] ;; 1) ;; *) exit 1 ;; esac')
        self.stub("agetty", f'echo agetty >>{self.log}')
        self.run_script("boot/getty", "tty1")
        self.assertEqual(self.log.read_text().splitlines(),
                         ["is-started greeter", "is-failed greeter", "is-started greeter",
                          "monitor", "is-started greeter", "monitor", "is-started greeter", "agetty"])


if __name__ == "__main__":
    unittest.main()
