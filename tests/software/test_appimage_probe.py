#!/usr/bin/env python3
"""Opening a program file must not block Software while its ELF header is read.

usage: test_appimage_probe.py BUILD    (BUILD is a src/shell build directory)

A FIFO stands in for a slow file. The software window must map and answer
before anything writes to the FIFO; writing a minimal ELF header then shows
the native program page. Needs labwc, dbus-daemon, at-spi2-core and Python
with GObject bindings, like tests/accessibility.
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

# 64 bytes: ELF magic, no AppImage "AI" marker and no /ld-linux interpreter.
ELF_HEADER = bytes.fromhex("7f454c46") + bytes(60)


def driver(result, fifo):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import atspi
    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])

    def pid():
        for _, p in bus.programs():
            try:
                if b"andesite-software" in Path(f"/proc/{p}/cmdline").read_bytes():
                    return p
            except OSError:
                continue
        return None

    def wait_tree(seconds, predicate):
        end = time.time() + seconds
        while time.time() < end:
            p = pid()
            if not p:
                time.sleep(0.1)
                continue
            try:
                tree = bus.tree(p, seconds=1)
            except TimeoutError:
                time.sleep(0.1)
                continue
            names = [n.name for n in tree.walk() if n.has(atspi.SHOWING)]
            if predicate(names):
                return p, names
            time.sleep(0.1)
        return pid(), []

    app = None
    outcome = "the software window did not appear"
    try:
        app, _ = wait_tree(10, lambda n: "Software" in n)
        if not app:
            raise AssertionError(outcome)
        # Sending a file to the running primary instance runs appimage_page_new
        # in its command-line handler, on its GTK main loop.
        subprocess.Popen(["andesite-software", fifo])
        app, names = wait_tree(5, lambda n: any("probe.bin" in x for x in n))
        if not app or not names:
            raise AssertionError("the file page did not appear while the file was unreadable")
        outcome = "the file page appeared before the file was readable"
        with open(fifo, "wb") as f:
            f.write(ELF_HEADER)
        app, names = wait_tree(5, lambda n: "Open" in n and "Program" in n)
        if not app or not names:
            raise AssertionError("the native program page did not appear after the ELF header arrived")
        outcome = "ok"
    except (AssertionError, OSError, TimeoutError) as e:
        outcome = f"{type(e).__name__}: {e}"
    Path(result).write_text(json.dumps(outcome))
    if app:
        try:
            os.kill(app, 15)
        except OSError:
            pass


def main():
    if sys.argv[1:2] == ["--driver"]:
        return driver(sys.argv[2], sys.argv[3])
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    build = Path(sys.argv[1]).resolve()
    app = build / "software/andesite-software"
    if not app.is_file():
        print(f"no {app}; build src/shell first", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="andesite-appimage-probe.") as temp:
        temp = Path(temp)
        fifo, result = temp / "probe.bin", temp / "result"
        os.mkfifo(fifo)
        env = dict(os.environ, MOCK_LIVE="1", NO_AT_BRIDGE="0",
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result} {fifo}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app)],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=45)
        try:
            outcome = json.loads(result.read_text())
        except (OSError, ValueError):
            print(f"driver did not finish\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
        if outcome != "ok":
            print(f"{outcome}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
    print("software AppImage/native file probe: passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
