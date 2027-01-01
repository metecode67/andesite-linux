"""Exercise the actual live initramfs functions with private, simulated mounts."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
INIT = TOP / "packages/andesite-initramfs/init"

STUBS = r'''
fail_test() { echo "TEST: $*" >&2; exit 90; }
dev=/fixture-live-device
copytoram=1 rootdelay=0 live=LABEL=test
medium=none ram=no copies=0 bind_attempts=0 mounts=0 lazy=0 rescued=0
[ "$CASE" != normal ] || copytoram=
modprobe() { :; }
wait_for() { :; }
splash() { :; }
warn() { printf 'WARN %s\n' "$*"; }
rescue() {
    if [ "$CASE" = unrecoverable ]; then
        [ "$medium" = none ] && [ "$ram" = yes ] &&
            [ "$(cat "$T/live/ram/andesite/rootfs.sfs")" = "root image" ] &&
            [ "$(cat "$T/live/ram/andesite/repo.marker")" = "package repo" ] ||
            fail_test "rescue lost the complete RAM copy"
        printf 'rescue kept complete RAM copy\n'
        exit 77
    fi
    if [ "$CASE" = manual-unmount ] && [ "$rescued" = 0 ]; then
        [ "$medium" = original ] && [ "$ram" = yes ] || fail_test "no medium in rescue"
        command rm -rf "$T/live/medium/andesite"
        medium=none rescued=1
        return 0
    fi
    if { [ "$CASE" = manual-restore ] || [ "$CASE" = mountinfo-error ]; } &&
       [ "$rescued" = 0 ]; then
        [ "$medium" = none ] && [ "$ram" = yes ] || fail_test "no RAM copy in rescue"
        command cp -a "$T/live/ram/andesite" "$T/live/medium/" || fail_test "manual restore"
        medium=original rescued=1
        printf 'manual restoration in rescue\n'
        return 0
    fi
    fail_test "unexpected rescue: $*"
}
# Only these two read-only probes are expected. No access to the host's
# devices, actual available memory, or mounts is needed.
du() {
    [ "$*" = "-sk $T/live/medium/andesite" ] || fail_test "du $*"
    [ "$CASE" != du-fail ] || { printf '12\t%s\n' "$2"; return 1; }
    [ "$CASE" != bad-size ] || { printf 'bad-size\t%s\n' "$2"; return 0; }
    printf '128\t%s\n' "$2"
}
sed() {
    [ "$#" = 3 ] && [ "$3" = /proc/meminfo ] || fail_test "sed $*"
    case $CASE in
      low-memory) echo 400100 ;;
      no-meminfo) : ;;
      meminfo-read-fail) echo 600000; return 1 ;; # partial, apparently adequate estimate
      *) echo 600000 ;;
    esac
}
awk() {
    [ "$#" = 4 ] && [ "$1" = -v ] && [ "$4" = /proc/self/mountinfo ] ||
        fail_test "unexpected awk $*"
    case "$2" in
      "m=$T/live/medium")
        if [ "$CASE" = mountinfo-error ] && [ ! -e "$T/mountinfo-error" ]; then
            # Reject even an apparently valid partial result if the reader failed.
            : >"$T/mountinfo-error"
            echo absent
            return 1
        fi
        [ "$medium" = none ] && echo absent || echo mounted ;;
      "m=$T/live/ram") [ "$ram" = no ] && echo absent || echo mounted ;;
      *) fail_test "unknown mount state $*" ;;
    esac
}
mount() {
    target=
    for arg do target=$arg; done
    case "$1:$2" in
      -o:ro)
        [ "$3" = "$dev" ] && [ "$4" = "$T/live/medium" ] ||
            fail_test "source mount $*"
        mounts=$((mounts + 1))
        if { [ "$CASE" = bind-recover-ram ] || [ "$CASE" = unrecoverable ] ||
             [ "$CASE" = manual-restore ]; } &&
           [ "$mounts" -gt 1 ]; then return 1; fi
        medium=original
        command mkdir -p "$T/live/medium/andesite"
        if [ "$CASE" != wrong-restored-medium ] || [ "$mounts" = 1 ]; then
            printf 'root image' >"$T/live/medium/andesite/rootfs.sfs"
            printf 'package repo' >"$T/live/medium/andesite/repo.marker"
        fi
        if [ "$mounts" -gt 1 ]; then
            case "$CASE" in
                manual-unmount)
                    [ "$mounts" -ne 2 ] || printf 'other root image' >"$T/live/medium/andesite/rootfs.sfs" ;;
                changed-image)
                    printf 'other root image' >"$T/live/medium/andesite/rootfs.sfs"
                    printf 'other package repo' >"$T/live/medium/andesite/repo.marker" ;;
                missing-repo) command rm -f "$T/live/medium/andesite/repo.marker" ;;
                changed-repo) printf 'changed repo' >"$T/live/medium/andesite/repo.marker" ;;
                extra-file) printf 'extra' >"$T/live/medium/andesite/extra" ;;
                hidden-extra) printf 'extra' >"$T/live/medium/andesite/.hidden" ;;
                # A redirected file can already be 0600 under umask 077, but never executable.
                wrong-mode) command chmod u+x "$T/live/medium/andesite/repo.marker" ;;
                fifo-repo)
                    command rm -f "$T/live/medium/andesite/repo.marker"
                    command mkfifo "$T/live/medium/andesite/repo.marker" ;;
                symlink-repo)
                    command rm -f "$T/live/medium/andesite/repo.marker"
                    command ln -s "$T/live/ram/andesite/repo.marker" "$T/live/medium/andesite/repo.marker" ;;
            esac
        fi
        ;;
      -t:tmpfs)
        case "$target" in
          "$T/live/ram")
            [ "$CASE" != ram-mount-fail ] || return 1
            ram=yes ;;
          "$T/live/cow") : ;;
          *) fail_test "unexpected tmpfs $*" ;;
        esac ;;
      --bind:*)
        [ "$2" = "$T/live/ram" ] && [ "$3" = "$T/live/medium" ] &&
            [ "$ram" = yes ] && [ "$medium" = none ] ||
            fail_test "unexpected bind $*"
        bind_attempts=$((bind_attempts + 1))
        [ "$CASE" != bind-fail ] && [ "$CASE" != unrecoverable ] &&
            [ "$CASE" != manual-restore ] || return 1
        case "$CASE" in
          bind-recover-ram|wrong-restored-medium|changed-image|missing-repo|changed-repo|extra-file|hidden-extra|wrong-mode|fifo-repo|symlink-repo|manual-unmount|cmp-error|stat-error|find-error|mountinfo-error)
            [ "$bind_attempts" != 1 ] || return 1 ;;
        esac
        command cp -a "$T/live/ram/andesite" "$T/live/medium/" || fail_test "fixture bind"
        medium=ram ;;
      -t:squashfs)
        [ "$4" = ro,loop ] && [ "$5" = "$T/live/medium/andesite/rootfs.sfs" ] &&
            [ -f "$5" ] && [ "$medium" != none ] || fail_test "no live image"
        ;;
      -t:overlay) : ;;
      *) fail_test "unexpected mount $*" ;;
    esac
}
umount() {
    if [ "$1" = -l ]; then lazy=1; shift; fi
    [ "$#" = 1 ] || fail_test "unexpected umount $*"
    case "$1" in
      "$T/live/medium")
        [ "$medium" = original ] || fail_test "wrong source"
        [ "$CASE" != medium-unmount-fail ] || return 1
        if [ "$CASE" = manual-unmount ] && [ "$mounts" = 2 ] && [ "$rescued" = 0 ]; then
            return 1
        fi
        command rm -rf "$T/live/medium/andesite"
        medium=none ;;
      "$T/live/ram")
        [ "$ram" = yes ] || fail_test "unexpected RAM unmount"
        if [ "$CASE" = busy-ram ] && [ "$lazy" = 0 ]; then return 1; fi
        command rm -rf "$T/live/ram/andesite"
        ram=no ;;
      *) fail_test "unexpected umount $*" ;;
    esac
}
cp() {
    [ "$#" = 3 ] && [ "$1" = -a ] && [ "$2" = "$T/live/medium/andesite" ] &&
        [ "$3" = "$T/live/ram/" ] || fail_test "unexpected copy $*"
    copies=$((copies + 1))
    # Model a partial allocated temporary file on an interrupted copy.
    if [ "$CASE" = copy-fail ] || [ "$CASE" = busy-ram ]; then
        command mkdir -p "$T/live/ram/andesite"
        printf 'partial copy' >"$T/live/ram/andesite/rootfs.sfs"
        return 1
    fi
    [ "$ram" = yes ] || fail_test "copy was attempted without its RAM mount"
    command cp "$@" || fail_test "fixture copy"
}
'''


class CopyToRam(unittest.TestCase):
    def boot(self, case):
        source = INIT.read_text()
        # Extract the real functions, omitting /init's actual privileged
        # startup. Replace only fixed paths with their private equivalents.
        start = source.index("\nmount_live() {")
        if "\ncopy_live_to_ram() {" in source:
            start = source.index("\ncopy_live_to_ram() {")
        if "\nsame_live_tree() {" in source:
            start = source.index("\nsame_live_tree() {")
        end = source.index("\nmount_root() {", start)
        functions = source[start:end]
        functions = functions.replace("base=/run/live", 'base="$T/live"')
        functions = functions.replace("/run/andesite", "$T/run-andesite")
        # Do not replace the rootfs directory under the live mount; the
        # mount command's target is mocked and no /root writes may occur.
        functions = functions.replace(" overlay /root", ' overlay "$T/root"')
        functions = functions.replace("overlay/. /root/", 'overlay/. "$T/root/"')
        with tempfile.TemporaryDirectory() as temp:
            env = dict(os.environ, T=temp, CASE=case)
            if case in ("cmp-error", "stat-error", "find-error"):
                wrapper = Path(temp) / case.split("-")[0]
                wrapper.write_text("#!/bin/sh\nexit 2\n")
                wrapper.chmod(0o700)
                env["PATH"] = temp + os.pathsep + env["PATH"]
            result = subprocess.run(
                ["sh", "-c", STUBS + functions + r'''
mount_live || fail_test "mount_live failed"
[ "$(cat "$T/live/medium/andesite/rootfs.sfs")" = "root image" ] || fail_test "lost image"
[ "$(cat "$T/live/medium/andesite/repo.marker")" = "package repo" ] || fail_test "lost repo"
if [ "$ram" = no ]; then
    [ ! -e "$T/live/ram/andesite" ] || fail_test "left a partial tree"
fi
printf 'medium=%s ram=%s copies=%s mounts=%s binds=%s lazy=%s\n' "$medium" "$ram" "$copies" "$mounts" "$bind_attempts" "$lazy"
'''], env=env, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 77 if case == "unrecoverable" else 0,
                             result.stdout + result.stderr)
            return result.stdout

    def test_success_and_regular_boot(self):
        self.assertIn("medium=ram ram=yes copies=1 mounts=1 binds=1", self.boot("success"))
        self.assertIn("medium=original ram=no copies=0 mounts=1 binds=0", self.boot("normal"))

    def test_failed_or_unsafe_allocation_keeps_original(self):
        for case in ("low-memory", "no-meminfo", "du-fail", "bad-size", "ram-mount-fail"):
            with self.subTest(case=case):
                self.assertIn("medium=original ram=no copies=0 mounts=1 binds=0", self.boot(case))

    def test_failed_memory_probe_rejects_even_numeric_partial_output(self):
        out = self.boot("meminfo-read-fail")
        self.assertIn("WARN cannot measure available memory", out)
        self.assertIn("medium=original ram=no copies=0 mounts=1 binds=0", out)

    def test_failed_copy_or_unmount_releases_the_copy(self):
        for case in ("copy-fail", "medium-unmount-fail", "busy-ram"):
            with self.subTest(case=case):
                out = self.boot(case)
                self.assertIn("medium=original ram=no copies=1 mounts=1 binds=0", out)
                self.assertIn("lazy=" + ("1" if case == "busy-ram" else "0"), out)

    def test_bind_failure_restores_source_or_uses_complete_copy(self):
        self.assertIn("medium=original ram=no copies=1 mounts=2 binds=1", self.boot("bind-fail"))
        self.assertIn("medium=ram ram=yes copies=1 mounts=2 binds=2", self.boot("bind-recover-ram"))
        self.assertIn("medium=ram ram=yes copies=1 mounts=2 binds=2", self.boot("wrong-restored-medium"))
        for case in ("changed-image", "missing-repo", "changed-repo", "extra-file", "hidden-extra",
                     "wrong-mode", "fifo-repo", "symlink-repo", "cmp-error", "stat-error", "find-error"):
            with self.subTest(case=case):
                self.assertIn("medium=ram ram=yes copies=1 mounts=2 binds=2", self.boot(case))
        self.assertIn("rescue kept complete RAM copy", self.boot("unrecoverable"))
        self.assertIn("medium=original ram=no copies=1 mounts=3 binds=1", self.boot("manual-unmount"))
        self.assertIn("medium=original ram=no copies=1 mounts=2 binds=2", self.boot("manual-restore"))
        out = self.boot("mountinfo-error")
        self.assertIn("manual restoration in rescue", out)
        self.assertIn("medium=original ram=no copies=1 mounts=1 binds=1", out)


if __name__ == "__main__":
    unittest.main()
