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
case "$1" in
apps) if [ ! -e "$STATE/apps-failed" ]; then
	: > "$STATE/apps-failed"
	exit 1
fi
	printf 'source\tDebian 13\n'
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
shift
have="$STATE/added"
case "$1" in
list) [ ! -e "$have" ] || printf 'app\tappimage-sail\tappimage-sail.desktop\tSail\tGo out\tUtility;\tsail\t2.0\t5000000\n' ;;
info) printf 'kind\tappimage\nid\tsail\nname\tSail\nversion\t2.0\nsize\t4000000\n'
	[ ! -e "$have" ] || printf 'installed\t1\n'
	[ -e "$STATE/runtime" ] || { [ -e "$have" ] || printf 'problem\truntime\n'; } ;;
add) echo x >> "$STATE/adds"; touch "$have"; printf 'id\tsail\n' ;;
remove) rm "$have" ;;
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

    try:
        # The first fetch fails; a second command must call foreign_load()
        # again because CATALOGUE has not changed.
        see("Programs from Debian", "The list of programs is not here yet")
        software()
        see("Programs from Debian 13", "2 programs are in the categories")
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
        assert (state / "added").exists()
        assert (state / "adds").read_text() == "x\n"  # once, although the page was read again in between
        software("andesite-software:installed")
        see("Sail")
        # When quarry-debian goes away, foreign_load() clears its programs; the
        # merged list and its watchers must be updated before a search runs.
        (state / "quarry-debian").unlink()
        software("--search", "harbor")
        see("Nothing Found")
        assert pid() is not None, "Software exited after quarry-debian was removed"
        tree = bus.tree(pid(), seconds=3)
        shown = [n.name for n in tree.walk() if n.has(atspi.SHOWING)]
        assert not any("Harbor Paint" in name for name in shown), \
            f"the removed Debian program is still in search: {shown}"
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
    with tempfile.TemporaryDirectory(prefix="andesite-software-test.") as temp:
        temp = Path(temp)
        for name, text in (("quarry-debian", DEBIAN), ("andesite-appimage", APPIMAGE)):
            (temp / name).write_text(text)
            (temp / name).chmod(0o755)
        (temp / "Sail.AppImage").write_bytes(b"test fixture\n")
        result = temp / "result"
        env = dict(os.environ, PATH=f"{temp}:{os.environ['PATH']}", STATE=str(temp), MOCK_LIVE="1", NO_AT_BRIDGE="0",
                   MOCK_APPIMAGE_RUNTIME_MARKER=str(temp / "runtime"), MALLOC_PERTURB_="165",
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(build / "software/andesite-software")],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=120)
        outcome = json.loads(result.read_text()) if result.exists() else "the driver did not finish"
        if outcome != "ok":
            sys.exit(f"{outcome}\n{run.stdout}\n{run.stderr}")
    print("programs from elsewhere in Software: passed")


if __name__ == "__main__":
    main()
