#!/usr/bin/env python3
"""Software's command-line tab options leave a detail page and show their page.

usage: test_command_line.py BUILD    (BUILD is a src/shell build directory)

Needs what test_file_install.py needs. The mock daemon supplies the packages
and the driver uses the accessibility tree to see which page is on screen.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]


def driver(result):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import atspi
    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
    state, steps = [], []

    def pid():
        for _, p in bus.programs():
            try:
                if b"andesite-software" in Path(f"/proc/{p}/cmdline").read_bytes():
                    return p
            except OSError:
                continue

    def names():
        p = pid()
        if not p:
            return []
        try:
            return [n.name for n in bus.tree(p, seconds=3).walk() if n.has(atspi.SHOWING) and n.name]
        except TimeoutError:
            return []

    def wait_for(wanted, absent=(), seconds=12):
        end, shown = time.time() + seconds, []
        while time.time() < end:
            shown = names()
            if any(wanted in n for n in shown) and not any(a in n for n in shown for a in absent):
                return
            time.sleep(0.15)
        raise AssertionError(f"{wanted!r} did not replace {absent}; showing {shown}")

    def software(*args):
        subprocess.Popen(["andesite-software", *args])

    def detail(package, text):
        steps.append(f"--details {package}")
        software("--details", package)
        wait_for("Space on Disk", seconds=10)
        wait_for(text, seconds=10)

    try:
        end = time.time() + 10
        while time.time() < end and not pid():
            time.sleep(0.1)
        assert pid(), "Software did not start"
        detail("curl", "Command line tool for transferring data")
        steps.append("--installed")
        software("--installed")
        wait_for("System and Command Line", absent=("Space on Disk",))

        detail("mpv", "Play movies and songs")
        steps.append("--updates")
        software("--updates")
        wait_for("Automatic Updates", absent=("Space on Disk",))

        detail("git", "Distributed version control")
        steps.append("--search curl")
        software("--search", "curl")
        wait_for("Other Software", absent=("Space on Disk",))
        outcome = "ok"
    except AssertionError as e:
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
    app = build / "software/andesite-software"
    if not app.is_file():
        print(f"no {app}; build src/shell first", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="andesite-software-cli.") as temp:
        temp = Path(temp)
        result = temp / "result"
        env = dict(os.environ, MOCK_LIVE="1", NO_AT_BRIDGE="0",
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app)],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=90)
        try:
            outcome = json.loads(result.read_text())
        except (OSError, ValueError):
            print(f"the driver did not finish\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
        if outcome != "ok":
            print(f"{outcome}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
    print("Software command-line tabs: passed")


if __name__ == "__main__":
    sys.exit(main())
