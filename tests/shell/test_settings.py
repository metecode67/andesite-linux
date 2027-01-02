#!/usr/bin/env python3
"""Settings: unreadable or too-large account pictures explain themselves, and a picture loads.

usage: test_settings.py BUILD    (BUILD is a src/shell build directory)

Needs labwc, wtype, dbus-daemon, at-spi2-core and Python with GObject bindings, like
tests/accessibility.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import zlib

TOP = Path(__file__).resolve().parents[2]


def png(width, height, color):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = (b"\0" + bytes(color) * width) * height
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 1)) + chunk(b"IEND", b""))


def driver(program):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import gi
    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import GdkPixbuf, Gio, GLib
    import atspi

    home = Path(os.environ["HOME"])
    home.mkdir(parents=True, exist_ok=True)
    (home / "bad.png").write_bytes(b"\x89PNG\r\n\x1a\n" + b"not a picture")
    (home / "wide.png").write_bytes(png(16385, 1, (20, 40, 60)))  # a valid picture wider than the edge limit
    (home / "good.png").write_bytes(png(1200, 800, (200, 100, 50)))
    icon = Path(os.environ["XDG_RUNTIME_DIR"]) / "mock-icon-mara.png"
    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
    session = Gio.DBusConnection.new_for_address_sync(os.environ["DBUS_SESSION_BUS_ADDRESS"], atspi.CLIENT, None, None)

    def wait(what, find, seconds=10, pid=None):
        end = time.time() + seconds
        while time.time() < end:
            try:
                found = find()
                if found:
                    return found
            except (GLib.Error, TimeoutError):
                pass
            time.sleep(0.05)
        tree = ""
        if pid:
            try:
                tree = "\n" + "\n".join(map(str, bus.tree(pid, seconds=1).walk()))
            except (GLib.Error, TimeoutError):
                pass
        sys.exit(f"not seen: {what}{tree}")

    def nodes(pid):
        return list(bus.tree(pid, seconds=3).walk())

    def shown(pid, name, role=None):
        return next((n for n in nodes(pid) if n.has(atspi.SHOWING) and name in n.name and
                     (role is None or n.role == role)), None)

    def activate(pid):
        end = time.time() + 10
        while True:
            try:
                session.call_sync("org.andesite.Settings", "/org/andesite/Settings", "org.freedesktop.Application",
                                  "ActivateAction", GLib.Variant("(sava{sv})", ("page", [GLib.Variant("s", "users")], {})),
                                  None, 0, 5000, None)
                return
            except GLib.Error:
                if time.time() > end:
                    raise
                time.sleep(0.1)

    def choose(pid, path):
        button = wait("the picture button", lambda: next(
            (n for item in nodes(pid) if item.name == "Mara Stone" for n in item.walk()
             if n.role == "button" and ("Choose a picture" in n.description or n.name == "Choose a picture")), None), pid=pid)
        bus.press(button)
        wait("the file dialog", lambda: shown(pid, "Pick a File", "dialog"), pid=pid)

        def location():
            entry = next((n for n in nodes(pid) if n.role == "text box" and n.has(atspi.SHOWING, atspi.FOCUSED)), None)
            if not entry:  # the dialog is there a little before the compositor gives it the keyboard
                subprocess.run(["wtype", "-M", "ctrl", "-k", "l", "-m", "ctrl"], check=True)
                time.sleep(0.5)
            return entry

        entry = wait("the location entry", location, pid=pid)
        bus.type(entry, str(path))
        time.sleep(0.2)
        open_button = wait("Open", lambda: next(
            (n for n in nodes(pid) if n.role == "button" and n.name == "Open" and n.has(atspi.SHOWING)), None), pid=pid)
        bus.press(open_button)
        wait("the file dialog to close", lambda: not shown(pid, "Pick a File", "dialog"), pid=pid)

    def case(title, name, expect_picture=False):
        (icon.unlink(missing_ok=True))
        p = subprocess.Popen([program])
        try:
            wait("Settings", lambda: any(pid == p.pid for _, pid in bus.programs()), pid=p.pid)
            time.sleep(0.5)
            activate(p.pid)
            choose(p.pid, home / name)
            if expect_picture:
                wait("the account picture", lambda: icon.exists() and icon.stat().st_size > 0, pid=p.pid)
                picture = GdkPixbuf.Pixbuf.new_from_file(str(icon))
                assert (picture.get_width(), picture.get_height()) == (256, 256), \
                    (picture.get_width(), picture.get_height())
                assert not shown(p.pid, "This picture cannot be read"), "a readable picture was refused"
            else:
                wait("the error toast", lambda: shown(p.pid, "This picture cannot be read"), pid=p.pid)
            print(f"settings: {title}", flush=True)
        finally:
            p.terminate()
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()

    case("an unreadable account picture shows the error toast", "bad.png")
    case("a too-large account picture shows the error toast", "wide.png")
    case("a large square crop becomes the 256 pixel account picture", "good.png", expect_picture=True)
    return 0


if len(sys.argv) == 3 and sys.argv[1] == "--driver":
    sys.exit(driver(sys.argv[2]))
if len(sys.argv) != 2:
    sys.exit(__doc__)
build = Path(sys.argv[1]).resolve()
sys.exit(subprocess.run([TOP / "tests/mock/run", build, sys.executable, "-B", __file__, "--driver",
                         build / "settings/andesite-settings"], timeout=90).returncode)
