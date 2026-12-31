#!/usr/bin/env python3
"""A refused Wi-Fi password can be corrected where it was typed, in Quick settings.

usage: test_quick_wifi.py BUILD    (BUILD is a src/shell build directory)

Needs labwc, wtype, dbus-daemon, at-spi2-core and Python with GObject bindings, like tests/accessibility.
"""
import os
from pathlib import Path
import subprocess
import sys
import time

TOP = Path(__file__).resolve().parents[2]


def driver(shell):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    from gi.repository import Gio, GLib
    import atspi

    p = subprocess.Popen([shell])
    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])

    def wait(what, find, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if found := find():
                    return found
            except (GLib.Error, TimeoutError):
                pass
            time.sleep(0.1)
        sys.exit(f"not seen: {what}")

    def shown(name):
        return next((n for n in bus.tree(p.pid, seconds=3).walk() if n.name == name and n.has(atspi.SHOWING)), None)

    def key(name):
        subprocess.run(["wtype", "-k", name], check=True)
        time.sleep(0.2)

    def field():
        n = shown("Password for Neighbours")
        return n if n and n.has(atspi.SENSITIVE) else None

    try:
        wait("the shell", lambda: any(pid == p.pid for _, pid in bus.programs()))
        time.sleep(1)
        Gio.bus_get_sync(Gio.BusType.SESSION).call_sync("org.andesite.Shell1", "/org/andesite/Shell1", "org.andesite.Shell1",
                                                        "ToggleQuickSettings", None, None, 0, 5000, None)
        bus.press(wait("the arrow of Wi-Fi", lambda: shown("Show networks")))
        wait("the network", lambda: shown("Neighbours"))
        for step in ["Tab"] * 4 + ["Down"] * 4:
            if shown("Neighbours").has(atspi.FOCUSED):
                break
            key(step)
        key("Return")
        bus.type(wait("the password field", field), "wrong password")
        key("Return")
        wait("the attempt", lambda: shown("Password for Neighbours") and not field(), 5)
        bus.type(wait("the field again after the refusal", field), "the right password")
        key("Return")
        wait("the network as connected", lambda: shown("Neighbours, Connected, in use"))
        print("quick settings: a refused Wi-Fi password can be corrected")
        return 0
    finally:
        p.terminate()


if len(sys.argv) == 3 and sys.argv[1] == "--driver":
    sys.exit(driver(sys.argv[2]))
if len(sys.argv) != 2:
    sys.exit(__doc__)
build = Path(sys.argv[1]).resolve()
sys.exit(subprocess.run([TOP / "tests/mock/run", build, sys.executable, "-B", __file__, "--driver", build / "shell/andesite-shell"], timeout=60).returncode)
