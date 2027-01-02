#!/usr/bin/env python3
"""Software shows programs from another distribution, and AppImages, next to its own.

usage: test_foreign.py BUILD    (BUILD is a src/shell build directory)

Needs what test_file_install.py needs. Small scripts stand in for quarry-debian and
andesite-appimage; the mock daemon installs."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]

DEBIAN = r"""#!/bin/sh
shift # --porcelain
[ -e "$ANDESITE_TEST_CATALOGUE" ] || { echo "There is no list of packages yet." >&2; exit 1; }
case "$1" in
apps) printf 'source\tDebian 13\n'
	printf 'app\tdebian-harbor\tharbor.desktop\tHarbor Paint\tDraw harbours\tGraphics;\tharbor\n'
	printf 'app\tdebian-broken\tbroken.desktop\tBroken Paint\tDraw nothing\tGraphics;\tbroken\n' ;;
search) printf 'package\tdebian-libharbor1\t1.0\t\tlibs\tharbor library\n' ;;
info) case "$3" in
	*broken) printf 'name\tdebian-broken\nversion\t1\ninstalled\t\nproblem\tbroken needs systemd\n' ;;
	*) printf 'name\tdebian-harbor\nversion\t1.0-1\ninstalled\t\nsummary\tDraw harbours\nsource\tDebian 13, trixie\ndownload\t1000000\ndisk\t3000000\npackages\t12\nproblem\t\n' ;;
	esac ;;
esac
"""
APPIMAGE = r"""#!/bin/sh
# Sail is a 64-bit program, and Oars a 32-bit one
shift
name=Sail id=sail bits=
case "$*" in *[Oo]ars*) name=Oars id=oars bits=32 ;; esac
case "$1" in
list) for x in Sail Oars; do
	l=$(echo $x | tr SO so)
	[ ! -e "$STATE/added-$l" ] || printf 'app\tappimage-%s\tappimage-%s.desktop\t%s\tGo out\tUtility;\tsail\t2.0\t5000000\n' $l $l $x; done ;;
info) printf 'kind\tappimage\nid\t%s\nname\t%s\nversion\t2.0\nsize\t4000000\n' $id $name
	[ ! -e "$STATE/added-$id" ] || printf 'installed\t1\n'
	[ -e "$STATE/runtime$bits" ] || { [ -e "$STATE/added-$id" ] || printf 'problem\truntime%s\n' "$bits"; } ;;
add) echo $id >> "$STATE/adds"; touch "$STATE/added-$id"; printf 'id\t%s\n' $id ;;
remove) rm "$STATE/added-$id" ;;
esac
"""


def driver(result):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import atspi
    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
    state, steps = Path(os.environ["STATE"]), []

    def pid():
        for _, p in bus.programs():
            try:
                if b"andesite-software" in Path(f"/proc/{p}/cmdline").read_bytes():
                    return p
            except OSError:
                continue

    def see(*wanted, role=None, seconds=12):
        """Waits until all of these names are on the screen, and returns the last one."""
        end, names = time.time() + seconds, []
        while time.time() < end:
            p = pid()
            try:
                nodes = [n for n in bus.tree(p, seconds=3).walk() if n.has(atspi.SHOWING)] if p else []
            except TimeoutError:
                nodes = []
            names = [n.name for n in nodes if n.name]
            match = next((n for n in nodes if wanted[-1] in n.name and role in (None, n.role)), None)
            if match is not None and all(any(w in n for n in names) for w in wanted):
                steps.append(wanted[-1])
                return match
            time.sleep(0.15)
        raise AssertionError(f"{wanted} did not appear; there is {names}")

    def software(*args):
        subprocess.Popen(["andesite-software", *args])

    def everything():
        software("--search", "harbor")
        see("Apps from Debian 13", "Harbor Paint", "Other Software from Debian 13", "debian-libharbor1")
        software("--details", "debian-harbor")
        bus.press(see("From Debian 13", "Other Packages It Needs", "Install", role="button"))
        see("Cancel", role="button")
        # Let the preceding mock job settle before opening another page.
        see("From Debian 13", "Install", role="button")
        software("--details", "debian-broken")
        node = see("This program cannot be installed", "broken needs systemd")
        assert node is not None
        software(str(state / "Sail.AppImage"))
        button = see("Only open programs you trust", "It needs libraries that are not here yet", "Add to Start", role="button")
        assert not (state / "runtime").exists()
        bus.press(button)
        see("Sail", "Remove", role="button", seconds=20)
        assert (state / "runtime").exists()  # set by successful mock runtime installation
        assert not (state / "runtime32").exists()
        assert (state / "adds").read_text() == "sail\n"  # once, although the page was read again in between
        software(str(state / "Oars.AppImage"))  # the libraries that are here now are not the ones that it needs
        bus.press(see("Oars", "It needs libraries that are not here yet", "Add to Start", role="button"))
        see("Oars", "Remove", role="button", seconds=20)
        assert (state / "runtime32").exists()
        assert (state / "adds").read_text() == "sail\noars\n"
        software("--installed")
        see("Sail", "Oars", "Apps")

    first = os.environ.get("FIRST")
    try:
        if first == "live":
            see("Programs from Debian", "Load List", role="button")
            software("--details", "debian-harbor")
            bus.press(see("This Program Was Made for Debian", "The list of programs is not here yet", "Load List", role="button"))
            see("From Debian 13", "Install", role="button")
        else:
            if first == "later":
                see("The list of programs is not here yet", "Load List", role="button")
                (state / "network").touch()
            see("Programs from Debian 13", "2 programs are in the categories")
        if not first:
            everything()
        outcome = "ok"
    except (AssertionError, StopIteration) as e:
        outcome = f"{type(e).__name__}: {e}; after {steps}"
    Path(result).write_text(json.dumps(outcome))
    if pid():
        os.kill(pid(), 15)


def main():
    if sys.argv[1:2] == ["--driver"]:
        return driver(sys.argv[2])
    if len(sys.argv) != 2:
        sys.exit(__doc__.strip())
    build = Path(sys.argv[1]).resolve()
    run(build)
    run(build, "installed")  # the list comes by itself when Software is first open
    run(build, "later")  # or when there is a network
    run(build, "live")  # but it would fill the memory there
    print("programs from elsewhere in Software: passed")


def run(build, first=""):
    with tempfile.TemporaryDirectory(prefix="andesite-software-test.") as temp:
        temp = Path(temp)
        for name, text in (("quarry-debian", DEBIAN), ("andesite-appimage", APPIMAGE)):
            (temp / name).write_text(text)
            (temp / name).chmod(0o755)
        for name in ("Sail", "Oars"):
            (temp / f"{name}.AppImage").write_bytes(b"test fixture\n")
        result = temp / "result"
        if not first:
            (temp / "catalogue").touch()
        env = dict(os.environ, PATH=f"{temp}:{os.environ['PATH']}", STATE=str(temp), MOCK_LIVE="" if first in ("installed", "later") else "1", FIRST=first, MOCK_NETWORK_LATER=str(temp / "network") if first == "later" else "", NO_AT_BRIDGE="0",
                   ANDESITE_TEST_CATALOGUE=str(temp / "catalogue"),
                   MOCK_APPIMAGE_RUNTIME_MARKER=str(temp / "runtime"),
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        r = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(build / "software/andesite-software")],
                           cwd=TOP, env=env, text=True, capture_output=True, timeout=120)
        outcome = json.loads(result.read_text()) if result.exists() else "the driver did not finish"
        if outcome != "ok":
            sys.exit(f"{outcome}\n{r.stdout}\n{r.stderr}")


if __name__ == "__main__":
    main()
