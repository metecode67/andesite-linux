#!/usr/bin/env python3
"""Programs from Debian and AppImages in a started Andesite: turned on, installed and opened in Software.

  tests/debian/boot.py ISO REPO OUT    REPO is build/repo, where quarry-debian is; pictures go to OUT

Needs QEMU, KVM and the network. Like trial.sh this is for changes of this part, not for every pull request."""
import functools
import http.server
from pathlib import Path
import sys
import threading
import time

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "boot"))
from vm import VM, Failure, SLOW  # noqa: E402

GITHUB = "https://github.com/"
IMAGES = {"LocalSend": "localsend/localsend/releases/download/v1.17.0/LocalSend-1.17.0-linux-x86-64.AppImage",
          "KeePassXC": "keepassxreboot/keepassxc/releases/download/2.7.9/KeePassXC-2.7.9-x86_64.AppImage",
          "Joplin": "laurent22/joplin/releases/download/v3.3.13/Joplin-3.3.13.AppImage"}
DEB = "VSCodium/vscodium/releases/download/1.105.17075/codium_1.105.17075_amd64.deb"  # an Electron program
# package, command, seconds until it is there
PROGRAMS = (("gimp", "gimp", 25), ("vlc", "vlc tone.wav", 8), ("libreoffice-writer", "soffice --writer", 20), ("inkscape", "inkscape", 20),
            ("chromium", "chromium --no-first-run about:version", 15), ("featherpad", "featherpad", 6), ("xterm", "xterm -e top", 5))


def main(iso, repo, out):
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=repo))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    bad = []

    def say(text):
        print(f"[{time.strftime('%H:%M:%S')}] {text}", flush=True)

    with VM(Path(out), "foreign", uefi=True, iso=iso, memory=10240, log=say) as vm:
        vm.wait_picture("grub", 90)
        vm.key("ret")
        end = time.time() + 120 * SLOW
        while vm.colors("probe") < 200 or vm.is_splash():
            if time.time() > end:
                raise Failure("no desktop")
            time.sleep(2)
        time.sleep(6)
        vm.screenshot("0-desktop")
        # A shell of this session on the serial line
        vm.key("meta_l", "ret")
        time.sleep(4)
        vm.type("doas chmod 666 /dev/ttyS0; setsid bash -i </dev/ttyS0 >/dev/ttyS0 2>&1 & disown; exit\n")
        time.sleep(3)
        vm.prepare_shell()

        def wait(what, test, seconds):
            end, start = time.time() + seconds, time.time()
            while time.time() < end:
                if vm.run(f"({test}) >/dev/null 2>&1 && echo yes", check=False) == "yes":
                    say(f"{what}: {time.time() - start:.0f} s")
                    return True
                time.sleep(2)
            say(f"{what}: NOT after {seconds} s")
            bad.append(what)
            return False

        def show(name, command, seconds, close=True):
            vm.run(f"(setsid {command} >/tmp/log 2>&1 &)")
            time.sleep(seconds)
            vm.screenshot(name)
            if close:
                vm.key("alt", "f4")
                time.sleep(1.5)

        say("before: " + vm.run("echo DISPLAY=$DISPLAY; ls /tmp/.X11-unix; pgrep -l -i xwayland; grep Pss: /proc/$(pidof labwc)/smaps_rollup; "
                                "command -v quarry-debian; free -m | sed -n 2p; cat /proc/uptime", check=False))
        vm.run("doas rm -f /etc/quarry.d/0-medium.repo; pkill andesite-welcom", check=False)
        vm.run(f"printf 'url = http://10.0.2.2:{server.server_port}\\nsignature = optional\\n' | doas tee /etc/quarry.d/andesite.repo >/dev/null; doas quarry sync", 120)
        say(vm.run("doas quarry --yes install quarry-debian 2>&1 | tail -2; doas quarry sync 2>&1 | tail -2; doas quarry --yes install debian-gparted debian-bleachbit 2>&1 | tail -3", 400, check=False))
        say(vm.run("ls -la /usr/bin/pkexec /usr/libexec/gpartedbin /usr/bin/gparted; grep origin /var/lib/quarry/installed/debian-gparted/info", check=False))
        show("g1-live", "gparted", 10, close=False)
        say("live: " + vm.run("cat /tmp/log; env | grep -i display; ls /usr/bin/Xwayland; pgrep -a Xwayland; pgrep -a gpartedbin; tail -n 40 /run/andesite/gparted.log | grep -v ontconfig; doas dinitctl catlog andesited | tail -n 5; doas dmesg | tail -n 4", check=False))
        say("other: " + vm.run("pkexec bash; echo $?; pkexec --user nobody gparted; echo $?", check=False))
        time.sleep(1)
        vm.screenshot("g2-refused")
        vm.run("pkill gpartedbin; doas pkill gpartedbin; sleep 1", check=False)
        # as on an installed system: with a password
        say(vm.run("echo live:test1234 | doas chpasswd; doas rm /etc/andesite/live; echo removed", check=False))
        show("g3-asks", "gparted", 5, close=False)
        vm.type("wrong\n")
        time.sleep(4)
        vm.screenshot("g4-wrong")
        vm.type("test1234\n")
        time.sleep(10)
        vm.screenshot("g5-open")
        say("with a password: " + vm.run("cat /tmp/log; pgrep -a gpartedbin; grep Uid /proc/$(pgrep gpartedbin)/status; tail -n 5 /run/andesite/gparted.log; (setsid gparted > /tmp/log2 2>&1 &); sleep 3; cat /tmp/log2", check=False))
        vm.key("alt", "f4")
        time.sleep(3)
        vm.screenshot("g6-closed")
        say("closed: " + vm.run("pgrep -a gpartedbin; grep Uid /proc/$(pgrep gpartedbin)/status; tail -n 3 /tmp/log", check=False))
        show("g7-cancel", "gparted", 4, close=False)
        vm.key("esc")
        time.sleep(3)
        vm.screenshot("g8-cancelled")
        show("g9-bleachbit", "bleachbit", 10, close=False)
        vm.send("doas poweroff\n")
        vm.wait_off(90)
    print("Problems:", ", ".join(bad) or "none")
    return bool(bad)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
