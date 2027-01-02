#!/usr/bin/env python3
"""The shell's clocks, notifications and panels, in a headless compositor with a mock andesited.

usage: test_shell.py BUILD [NAME...]    (BUILD is a src/shell build directory)

Needs labwc, wlr-randr, wtype, dbus-daemon, at-spi2-core, a C compiler and Python with GObject bindings.
"""
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

TOP = Path(__file__).resolve().parents[2]
# A minute boundary must not fire a clock timer and hide a missing refresh after
# Suspend, so the clock test starts the shared clock at :01 through an integer
# offset in the ahead file instead of sleeping until a safe second.
SAFE_SECOND = 1


def clock_offset(second):
    """Seconds to add to the shared clock to put it at SAFE_SECOND."""
    return (SAFE_SECOND - second) % 60


# GLib reads the time of day here: it runs ahead by the seconds in a file, as after a sleep of that length.
CLOCK = """
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
int gettimeofday(struct timeval *t, void *zone)
{
    struct timespec now;
    long ahead = 0;
    FILE *f = fopen(getenv("CLOCK_AHEAD"), "re");
    if (f) {
        if (fscanf(f, "%ld", &ahead) != 1)
            ahead = 0;
        fclose(f);
    }
    clock_gettime(CLOCK_REALTIME, &now);
    t->tv_sec = now.tv_sec + ahead;
    t->tv_usec = now.tv_nsec / 1000;
    return 0;
}
"""


# Keys that plug a second monitor in and out.
LABWC = """<?xml version="1.0"?>
<labwc_config><keyboard>
<keybind key="F9"><action name="VirtualOutputAdd" output_name="SECOND"/></keybind>
<keybind key="F10"><action name="VirtualOutputRemove" output_name="SECOND"/></keybind>
</keyboard></labwc_config>
"""


# Two windows of one program that change their titles all the time.
WINDOWS = """
import gi
gi.require_version("Gtk", "4.0")
from gi.repository import GLib, Gtk
def start(app):
    windows = [Gtk.ApplicationWindow(application=app, title=f"Window {i}") for i in "AB"]
    for w in windows:
        w.present()
    count = iter(range(10 ** 6))
    GLib.timeout_add(200, lambda: [w.set_title(f"Window {i}, step {next(count)}") for i, w in zip("AB", windows)] and True)
app = Gtk.Application(application_id="org.example.Two")
app.connect("activate", start)
app.run()
"""


# A program with an icon and no window. Like KDE's, it has the item on another connection than the one that registers it.
TRAY = r"""
import sys
import gi
from gi.repository import Gio, GLib
V = GLib.Variant
kind, events = sys.argv[1:]
state = {"Id": V("s", "test"), "Title": V("s", "Lamp"), "Status": V("s", "Active"), "IconName": V("s", "no-such-icon"), "Menu": V("o", "/Menu"),
         "IconPixmap": V("a(iiay)", [(512, 512, bytes(4)), (40, 40, bytes(8)), (1, 1, bytes(5)), (32, 32, bytes([255, 250, 5, 200]) * 1024)])}
ITEM = '''<node><interface name="org.kde.StatusNotifierItem">%s
<signal name="NewTitle"/><signal name="NewStatus"><arg type="s"/></signal>%s</interface></node>''' % (
    "" if kind != "lamp" else '<method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>',
    "".join(f'<property name="{k}" type="{v.get_type_string()}" access="read"/>' for k, v in state.items()))
MENU = '''<node><interface name="com.canonical.dbusmenu">
<method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
<method name="GetLayout"><arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
<arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
<method name="Event"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/><arg type="u" direction="in"/></method>
</interface></node>'''

def entry(n, label, children=(), **props):
    kinds = {bool: "b", int: "i", str: "s"}
    return V("(ia{sv}av)", (n, {"label": V("s", label), **{k.replace("_", "-"): V(kinds[type(v)], v) for k, v in props.items()}}, list(children)))

def menu():
    hidden = [entry(1000 + i, "Hidden", visible=False) for i in range(5000 if kind == "flood" else 3)]
    return [entry(1, "Brighter", toggle_type="checkmark", toggle_state=1), entry(2, "", type="separator"),
            entry(3, "Colour", [entry(4, "Green")], children_display="submenu"), entry(5, "Broken", enabled=False), *hidden, entry(6, "Switch off")]

def note(text):
    with open(events, "a") as f:
        f.write(text + "\n")

def call(conn, sender, path, iface, method, args, inv):
    note(f"{method} {args.unpack()[0]}")
    if method == "GetLayout":
        inv.return_value(V("(u(ia{sv}av))", (1, (0, {}, menu()))))
    else:
        inv.return_value(V("(b)", (False,)) if method == "AboutToShow" else None)

def connect():
    return Gio.DBusConnection.new_for_address_sync(Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION),
                                                   Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION)

def change(fd, condition):
    words = sys.stdin.readline().split()
    if not words:
        sys.exit()
    state[words[0]] = V("s", words[1])
    item.emit_signal(None, "/StatusNotifierItem", "org.kde.StatusNotifierItem", f"New{words[0]}", V("(s)", (words[1],)) if words[0] == "Status" else None)
    return True

item, other, short = connect(), connect(), connect()
item.register_object("/StatusNotifierItem", Gio.DBusNodeInfo.new_for_xml(ITEM).interfaces[0], call, lambda c, s, p, i, name: state[name], None)
item.register_object("/Menu", Gio.DBusNodeInfo.new_for_xml(MENU).interfaces[0], call, None, None)
NAME = f"org.kde.StatusNotifierItem-{kind}-1"
item.call_sync("org.freedesktop.DBus", "/", "org.freedesktop.DBus", "RequestName", V("(su)", (NAME, 0)), None, 0, 5000, None)
for c in (other, short):
    c.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem",
                V("(s)", (NAME,)), None, 0, 5000, None)
short.close_sync(None)  # and the icon stays
GLib.io_add_watch(0, GLib.IO_IN | GLib.IO_HUP, change)
GLib.MainLoop().run()
"""


class Shell:
    def __init__(self, program, env):
        from gi.repository import Gio
        import atspi
        self.atspi = atspi
        self.p = subprocess.Popen([program], env={**os.environ, **env})
        self.bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
        self.session = Gio.bus_get_sync(Gio.BusType.SESSION)
        self.system = Gio.bus_get_sync(Gio.BusType.SYSTEM)
        self.wait("the shell", lambda: any(pid == self.p.pid for _, pid in self.bus.programs()))
        self.wait("the taskbar", lambda: self.shown("Start"))

    def wait(self, what, find, seconds=8):
        from gi.repository import GLib
        end = time.time() + seconds
        while time.time() < end:
            try:
                if found := find():
                    return found
            except (GLib.Error, TimeoutError):
                pass
            time.sleep(0.1)
        sys.exit(f"not seen: {what}")

    def all(self, name):
        return [n for n in self.bus.tree(self.p.pid, seconds=3).walk() if name in n.name and n.has(self.atspi.SHOWING)]

    def shown(self, name):
        return next(iter(self.all(name)), None)

    def call(self, method):
        self.session.call_sync("org.andesite.Shell1", "/org/andesite/Shell1", "org.andesite.Shell1", method, None, None, 0, 5000, None)

    def notify(self, summary, replaces=0, timeout=0, **hints):
        from gi.repository import GLib
        return self.session.call_sync(
            "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
            GLib.Variant("(susssasa{sv}i)", ("Test", replaces, "", summary, "", [], hints, timeout)), None, 0, 5000, None).unpack()[0]

    def daemon(self, method):
        self.system.call_sync("org.andesite.System1", "/org/andesite/System1", "org.andesite.System1.Power", method, None, None, 0, 5000, None)


def test_clock(shell, tmp):
    """After sleep, the clock of the lock screen and of the taskbar are right at once."""
    base = int((tmp / "ahead").read_text())
    def clock(ahead=0):
        return time.strftime("%H:%M", time.localtime(time.time() + base + ahead))
    shell.wait("the time on the taskbar", lambda: shell.shown(clock()))
    shell.call("Lock")
    shell.wait("the lock screen", lambda: shell.shown("Password"))
    (tmp / "ahead").write_text(str(base + 7200))
    shell.daemon("Suspend")
    shell.wait("the time on the lock screen and the taskbar after sleep", lambda: [n.role for n in shell.all(clock(7200))].count("label") == 2, 3)


def test_history(shell, tmp):
    """The history shows the last text of a notification that its program replaced, and how old each one is."""
    old = shell.notify("Copying 1 of 9")
    shell.notify("Something else")
    (tmp / "ahead").write_text("300")
    shell.notify("Copying 9 of 9", replaces=old)
    shell.call("ToggleNotifications")
    shell.wait("the new text", lambda: shell.shown("Copying 9 of 9"))
    texts = [n.name for n in shell.bus.tree(shell.p.pid, 3).walk() if n.role == "label" and n.has(shell.atspi.SHOWING)]
    texts = texts[texts.index("Copying 9 of 9") - 1:]
    assert texts[0] == "now" and texts[texts.index("Something else") - 1] == "5 min" and "Copying 1 of 9" not in texts, texts


def test_picture(shell, tmp):
    """A notification does not wait for its picture, and the rest of the desktop neither."""
    from gi.repository import GLib
    os.mkfifo(tmp / "picture")  # as slow as can be: whoever opens it waits until there is a writer
    try:
        shell.notify("With a picture", **{"image-path": GLib.Variant("s", str(tmp / "picture"))})
        shell.wait("the notification", lambda: shell.shown("With a picture"))
    finally:
        os.close(os.open(tmp / "picture", os.O_RDWR | os.O_NONBLOCK))
    shell.call("ToggleStart")


def test_monitor(shell, tmp):
    """Start opens at once after the monitor on which it was open is gone."""
    def key(name):
        subprocess.run(["wtype", "-k", name], check=True)
    search = "Search apps, settings, files"
    key("F9")
    shell.wait("a second taskbar", lambda: len(shell.all("Start")) == 2)
    shell.bus.press(shell.all("Start")[1])
    shell.wait("Start", lambda: shell.shown(search))
    key("F10")
    shell.wait("the end of the second monitor", lambda: len(shell.all("Start")) == 1 and not shell.shown(search))
    shell.call("ToggleStart")
    shell.wait("Start on the other monitor", lambda: shell.shown(search), 3)


def test_start_size(shell, tmp):
    """All apps and Power fit on a short display, including after switching pages."""
    from gi.repository import GLib
    shell.call("ToggleStart")

    def bounds(node):
        return shell.bus.ask(node.ref, "GetExtents", "org.a11y.atspi.Component", GLib.Variant("(u)", (1,)))

    for label in ("All apps", "Back"):
        shell.wait(label, lambda: shell.shown(label))
        tree = shell.bus.tree(shell.p.pid)
        _, _, screen_w, screen_h = bounds(tree.find("window", "Desktop"))
        assert (screen_w, screen_h) == (640, 480), "check the headless mode and wlr-randr"
        panel = tree.find("window", "Start")
        _, _, width, height = bounds(panel)
        assert width <= screen_w and height <= screen_h, (width, height)
        for name in (label, "Power"):
            x, y, w, h = bounds(panel.find("button", name))
            assert w > 0 and h > 0 and 0 <= x <= width - w and 0 <= y <= height - h, (name, x, y, w, h, width, height)
        shell.bus.press(panel.find("button", label))
    shell.wait("back on the pinned page", lambda: shell.shown("All apps"))


def test_area(shell, tmp):
    """The desktop goes on while a large part of the screen is saved as a picture."""
    from gi.repository import GLib
    width, height = 3840, 2160
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    noise = b"".join(b"\0" + os.urandom(width * 3) for _ in range(height))  # takes seconds to pack
    (tmp / "screen.png").write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                                     chunk(b"IDAT", zlib.compress(noise, 0)) + chunk(b"IEND", b""))
    (tmp / "bin/grim").write_text(f"#!/bin/sh\nexec cat {tmp}/screen.png\n")
    (tmp / "bin/grim").chmod(0o755)
    saved = []
    shell.session.call("org.andesite.Shell1", "/org/andesite/Shell1", "org.andesite.Shell1", "Screenshot", GLib.Variant("(s)", ("area",)),
                       None, 0, 60000, None, lambda c, r: saved.append(c.call_finish(r).unpack()[0]))
    shell.wait("the picture of the screen", lambda: shell.shown("Drag over the area"), 15)
    slowest, pressed = 0, 0
    while not saved:
        if time.time() > pressed + 8:
            subprocess.run(["wtype", "-k", "Return"], check=True)  # the first of a new keyboard gets lost at times
            pressed = time.time()
        began = time.time()
        shell.session.call_sync("org.andesite.Shell1", "/org/andesite/Shell1", "org.freedesktop.DBus.Properties", "Get",
                                GLib.Variant("(ss)", ("org.andesite.Shell1", "Locked")), None, 0, 60000, None)
        slowest = max(slowest, time.time() - began)
        GLib.MainContext.default().iteration(False)
        time.sleep(0.01)
    assert slowest < 0.5, f"the shell did not answer for {slowest:.1f} s"
    assert struct.unpack(">II", Path(saved[0]).read_bytes()[16:24]) == (width, height)


def test_preview(shell, tmp):
    """The preview of windows follows their titles without taking new pictures of them."""
    (tmp / "bin/grim").write_text(f"#!/bin/sh\necho >>{tmp}/pictures\n")
    (tmp / "bin/grim").chmod(0o755)
    windows = subprocess.Popen([sys.executable, "-c", WINDOWS])
    try:
        shell.bus.press(shell.wait("the program", lambda: shell.shown("org.example.Two")))
        def step():
            return max((int(n.name.split()[-1]) for n in shell.all("Window A, step")), default=0)
        first = shell.wait("the preview", step)
        shell.wait("newer titles", lambda: step() > first + 10)
        pictures = len((tmp / "pictures").read_text().splitlines())
        assert pictures == 2, f"{pictures} pictures of two windows"
    finally:
        windows.terminate()
        windows.wait(10)


def test_tray(shell, tmp):
    """A program without a window has an icon, and its menu opens."""
    from gi.repository import GLib
    events = tmp / "events"

    def item(kind):
        return subprocess.Popen([sys.executable, "-c", TRAY, kind, str(events)], stdin=subprocess.PIPE, text=True)

    def noted(text):
        return events.exists() and text in events.read_text().splitlines()

    def items():
        return shell.session.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties", "Get",
                                       GLib.Variant("(ss)", ("org.kde.StatusNotifierWatcher", "RegisteredStatusNotifierItems")), None, 0, 5000, None).unpack()[0]

    def change(program, text):
        program.stdin.write(text + "\n")
        program.stdin.flush()

    lamp = item("lamp")
    try:
        button = shell.wait("the icon", lambda: shell.shown("Lamp"))
        assert items() == ["org.kde.StatusNotifierItem-lamp-1"], items()
        if shutil.which("grim"):
            shell.wait("its colour", lambda: bytes([250, 5, 200]) * 12 in subprocess.run(["grim", "-t", "ppm", "-"], stdout=subprocess.PIPE, check=True).stdout)
        shell.bus.press(button)
        shell.wait("the press", lambda: noted("Activate 0"))
        change(lamp, "Title Lantern")
        shell.wait("its new name", lambda: shell.shown("Lantern"))
        change(lamp, "Status Passive")
        shell.wait("the icon to hide", lambda: not shell.shown("Lantern"))
        change(lamp, "Status Active")
        shell.wait("the icon again", lambda: shell.shown("Lantern"))
    finally:
        lamp.terminate()
        lamp.wait(10)
    shell.wait("the icon to go away", lambda: not shell.shown("Lantern") and not items())
    lamp = item("flood")  # so many entries that the shell stops reading
    try:
        shell.bus.press(shell.wait("the icon", lambda: shell.shown("Lamp")))
        shell.wait("the start of its menu", lambda: shell.shown("Broken") and not shell.shown("Switch off"))
    finally:
        lamp.terminate()
        lamp.wait(10)
    shell.wait("the icon to go away with its open menu", lambda: not shell.shown("Lamp") and not shell.shown("Broken"))
    lamp = item("menu")  # it has nothing else
    try:
        button = shell.wait("the icon", lambda: shell.shown("Lamp"))
        shell.bus.press(button)
        shell.wait("its menu", lambda: shell.shown("✓ Brighter") and shell.shown("Colour") and not shell.shown("Hidden"))
        shell.bus.press(shell.shown("Switch off"))
        shell.wait("the choice", lambda: noted("Event 6"))
        shell.bus.press(button)
        shell.wait("its menu again", lambda: shell.shown("Switch off"))
    finally:
        lamp.terminate()
        lamp.wait(10)
    shell.wait("the icon to go away with its open menu", lambda: not shell.shown("Lamp") and not shell.shown("Switch off"))


TESTS = {n[5:]: f for n, f in globals().items() if n.startswith("test_")}


def driver(program, tmp, name):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    tmp = Path(tmp)
    # A test that reads the clock starts on a safe second of its own; the shim
    # adds the same integer offset to the shell that test_clock expects here.
    base = clock_offset(time.localtime().tm_sec) if name == "clock" else 0
    (tmp / "ahead").write_text(str(base))
    shell = Shell(program, {"LD_PRELOAD": str(tmp / "clock.so"), "CLOCK_AHEAD": str(tmp / "ahead"), "PATH": f"{tmp}/bin:{os.environ['PATH']}"})
    try:
        TESTS[name](shell, tmp)
        print(f"shell: {TESTS[name].__doc__}", flush=True)
    finally:
        shell.p.terminate()
        shell.p.wait(10)


if len(sys.argv) == 5 and sys.argv[1] == "--driver":
    sys.exit(driver(*sys.argv[2:]))
if len(sys.argv) < 2:
    sys.exit(__doc__)
build = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as t:
    (Path(t) / "clock.c").write_text(CLOCK)
    subprocess.run([os.environ.get("CC", "cc"), "-w", "-shared", "-fPIC", "-o", f"{t}/clock.so", f"{t}/clock.c"], check=True)
    (Path(t) / "labwc").mkdir()
    (Path(t) / "bin").mkdir()
    (Path(t) / "labwc/rc.xml").write_text(LABWC)
    failed = 0
    for name in sys.argv[2:] or TESTS:  # each with a compositor and buses of its own
        size = ["-g", "640x480"] if name == "start_size" else []
        failed |= subprocess.run([TOP / "tests/mock/run", *size, build, sys.executable, "-B", __file__, "--driver", build / "shell/andesite-shell", t, name],
                                 env={**os.environ, "LABWC_CONFIG": f"{t}/labwc"}, timeout=60).returncode
    sys.exit(failed)
