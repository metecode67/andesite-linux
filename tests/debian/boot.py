#!/usr/bin/env python3
"""Programs from Debian and AppImages in a started Andesite: found, installed and opened in Software.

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
        vm.run(f"printf 'url = http://10.0.2.2:{server.server_port}\\nsignature = optional\\n' | doas tee /etc/quarry.d/andesite.repo >/dev/null; doas env QUARRY_AUTOMATIC=1 quarry sync", 120)
        if vm.run("command -v quarry-debian >/dev/null && ! test -e /var/cache/quarry-debian/catalogue.db && echo yes", check=False) != "yes":
            say("it should be here, without a list")
            bad.append("installed at first")
        show("1-software", "andesite-software", 5, close=False)
        vm.click(0.769, 0.3225)  # Load List
        time.sleep(2)
        vm.screenshot("2-loading")
        if not wait("list loaded in Software", "test -s /var/cache/quarry-debian/catalogue.db", 90):
            vm.run("doas quarry sync", 180)
        time.sleep(4)
        vm.screenshot("3-loaded")
        show("4-gimp-page", "andesite-software --details debian-gimp", 5, close=False)
        vm.key("ret")  # Install has the focus
        time.sleep(6)
        vm.screenshot("5-installing")
        if wait("GIMP installed in Software", "command -v gimp", 240):
            time.sleep(5)
            vm.screenshot("6-installed")
            vm.key("ret")  # and now Open
            time.sleep(25)
            vm.screenshot("7-opened")
            vm.run("pkill gimp", check=False)
        vm.run("pkill andesite-softwa", check=False)
        names = " ".join("debian-" + p for p, _, _ in PROGRAMS)
        say(vm.run(f"time doas quarry --yes install {names} debian-runtime 2>&1 | tail -3; df -m / | tail -1; quarry list | grep -c debian-", 600, check=False)[-700:])
        vm.run("python3 -c \"import wave,struct,math; w=wave.open('tone.wav','wb'); w.setparams((1,2,48000,0,'NONE','')); "
               "w.writeframes(b''.join(struct.pack('<h',int(9000*math.sin(i/17))) for i in range(48000*20)))\"", check=False)
        for package, command, seconds in PROGRAMS:
            show(f"8-{package}", command, seconds, close=False)
            say(f"{package}: " + vm.run("pgrep -l -i xwayland; wpctl status | grep -iE 'vlc' | head -2; tail -n 2 /tmp/log | cut -c1-200", check=False).replace("\n", " | "))
            vm.run(f"pkill -f {command.split()[0]}", check=False)
            time.sleep(1)
        vm.run(f"curl -fsSL -o codium.deb {GITHUB}{DEB}", 180)
        show("9-deb-page", "andesite-software ~/codium.deb", 6, close=False)
        vm.key("ret")  # Install
        if wait("VSCodium installed from a .deb file", "test -e /usr/share/applications/codium.desktop", 90):
            time.sleep(3)
            vm.screenshot("9-deb-installed")
            show("9-deb", "codium", 20, close=False)
            say("VSCodium: " + vm.run("tail -n 3 /tmp/log | cut -c1-200; codium --version | head -1", check=False).replace("\n", " | "))
        vm.run("pkill andesite-softwa; pkill -f share/codium", check=False)
        for name, address in IMAGES.items():
            vm.run(f"curl -fsSL -o {name}.AppImage {GITHUB}{address}", 180)
            show(f"9-{name}-page", f"andesite-appimage open ~/{name}.AppImage", 5, close=False)
            vm.key("ret")  # Add to Start
            if wait(f"{name} added to Start", f"test -e ~/.local/share/applications/appimage-{name.lower()}.desktop", 60):
                time.sleep(3)
                vm.screenshot(f"9-{name}-added")
                show(f"9-{name}", f"andesite-appimage open ~/{name}.AppImage", 15, close=False)
                say(f"{name}: " + vm.run("pgrep -l -i xwayland; tail -n 2 /tmp/log | cut -c1-200", check=False).replace("\n", " | "))
            vm.run("pkill andesite-softwa; pkill -f appimages/", check=False)
            time.sleep(1)
        vm.key("meta_l")
        time.sleep(2)
        vm.screenshot("10-start")
        vm.key("esc")
        say(vm.run(f"time doas quarry --yes remove --autoremove {names} debian-codium debian-runtime 2>&1 | tail -2; quarry list | grep -c debian-; "
                   "ls /usr/lib/x86_64-linux-gnu /lib64/ld-linux* /usr/lib/locale; doas quarry verify | tail -3", 300, check=False)[-900:])
        vm.send("doas poweroff\n")
        vm.wait_off(90)
    print("Problems:", ", ".join(bad) or "none")
    return bool(bad)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
