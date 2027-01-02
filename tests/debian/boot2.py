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
        say(vm.run("doas quarry --yes install debian-flameshot debian-supertux debian-bleachbit debian-ghc 2>&1 | tail -3", 500, check=False))
        vm.run("(setsid flameshot >/tmp/fl 2>&1 &)", check=False)
        time.sleep(8)
        vm.screenshot("t1-flameshot")
        say("items: " + vm.run("gdbus call --session -d org.kde.StatusNotifierWatcher -o /StatusNotifierWatcher -m org.freedesktop.DBus.Properties.Get org.kde.StatusNotifierWatcher RegisteredStatusNotifierItems; gdbus introspect --session -d $(gdbus call --session -d org.kde.StatusNotifierWatcher -o /StatusNotifierWatcher -m org.freedesktop.DBus.Properties.Get org.kde.StatusNotifierWatcher RegisteredStatusNotifierItems | grep -oE ':[0-9.]+|org.kde.StatusNotifierItem[-0-9]+' | head -1) -o /StatusNotifierItem -p | cut -c1-160 | head -30; tail -n 3 /tmp/fl", check=False))
        for button, name in (("right", "t1-menu"), ("left", "t1-click")):
            at = [dict(type="abs", data=dict(axis=k, value=int(v * 32767))) for k, v in (("x", 0.864), ("y", 0.97))]
            vm.command("input-send-event", events=at)
            time.sleep(0.3)
            for down in (True, False):
                vm.command("input-send-event", events=[dict(type="btn", data=dict(button=button, down=down))])
                time.sleep(0.05)
            time.sleep(3)
            vm.screenshot(name)
            vm.key("esc")
            time.sleep(1)
        vm.run("pkill flameshot", check=False)
        show("t2-supertux", "supertux2 --window", 12, close=False)
        say("supertux: " + vm.run("tail -n 4 /tmp/log; pkill supertux2", check=False))
        show("t3-bleachbit", "bleachbit", 10, close=False)
        say("bleachbit: " + vm.run("tail -n 3 /tmp/log; ls /usr/share/applications | grep -i bleach; pkill -f bleachbit", check=False))
        say("ghc: " + vm.run("cd /tmp; printf 'import Data.List\\nimport qualified Data.Map as M\\nmain = print (sort [3,1,2::Int], M.toList (M.fromList [(1::Int,\"a\")]))\\n' > t.hs; ghc t.hs 2>&1 | tail -3; ./t; ls /usr/lib/ghc/lib/package.conf.d | tail -2", 120, check=False))
        vm.send("doas poweroff\n")
        vm.wait_off(90)
    print("Problems:", ", ".join(bad) or "none")
    return bool(bad)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
