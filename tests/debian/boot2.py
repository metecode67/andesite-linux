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
        vm.run(f"printf 'url = http://10.0.2.2:{server.server_port}\\nsignature = optional\\n' | doas tee /etc/quarry.d/andesite.repo >/dev/null", 20)
        say(vm.run("for p in quarry-debian gpgv; do grep -E '^(name|size|version|release)' /var/lib/quarry/installed/$p/info; done; ls /var/cache/quarry-debian /var/lib/quarry-debian; pgrep -u quarry-debian -a", check=False))
        say("automatic: " + vm.run("time doas env QUARRY_AUTOMATIC=1 quarry sync 2>&1 | tail -3; ls /var/cache/quarry-debian", 60, check=False))
        show("h1-live", "andesite-software", 6, close=False)
        say("live, no list: " + vm.run("ls -la /var/cache/quarry-debian", check=False))
        vm.run("pkill andesite-softwa; sleep 1", check=False)
        # as on an installed system
        say(vm.run("echo live:test1234 | doas chpasswd; doas rm /etc/andesite/live; doas pkill -x andesited; sleep 4; pgrep -a andesited", 30, check=False))
        show("h2-first", "andesite-software", 2, close=False)
        wait("the list came by itself", "test -s /var/cache/quarry-debian/catalogue.db", 90)
        time.sleep(4)
        vm.screenshot("h3-list")
        say("list: " + vm.run("du -sm /var/cache/quarry-debian /var/lib/quarry-debian; cat /proc/net/dev | tail -2; quarry-debian search featherpad | head -3; tail -n 3 /tmp/log", check=False))
        show("h4-page", "andesite-software --details debian-featherpad", 6, close=False)
        vm.key("ret")
        time.sleep(4)
        vm.type("test1234\n")
        if wait("FeatherPad installed in Software", "command -v featherpad", 120):
            time.sleep(3)
            vm.screenshot("h5-installed")
            show("h6-featherpad", "featherpad", 6, close=False)
        # without a list again: a .deb file, and the terminal
        vm.run("pkill featherpad; pkill andesite-softwa; doas quarry --yes remove debian-featherpad; doas rm -f /var/cache/quarry-debian/catalogue.db", 60, check=False)
        say("terminal: " + vm.run("time doas quarry --yes install debian-xterm 2>&1 | tail -3; ls /var/cache/quarry-debian; command -v xterm", 200, check=False))
        show("h7-xterm", "xterm -e top", 5, close=False)
        vm.run("pkill xterm; doas rm -f /var/cache/quarry-debian/catalogue.db; cd; curl -fsSL -o bat.deb https://github.com/sharkdp/bat/releases/download/v0.25.0/bat_0.25.0_amd64.deb", 60, check=False)
        show("h8-deb", "andesite-software ~/bat.deb", 15, close=False)
        say("deb: " + vm.run("ls -la ~/bat.deb /var/cache/quarry-debian; tail -n 3 /tmp/log", check=False))
        vm.send("doas poweroff\n")
        vm.wait_off(90)
    print("Problems:", ", ".join(bad) or "none")
    return bool(bad)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
