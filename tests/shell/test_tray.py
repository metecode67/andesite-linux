#!/usr/bin/env python3
"""A made-up StatusNotifierItem appears in the taskbar, is pressed, changes and goes away.

usage: test_tray.py BUILD
"""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

TOP = Path(__file__).resolve().parents[2]

ITEM = r'''
import os, sys
from pathlib import Path
import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

NAME = "org.kde.StatusNotifierItem.Test"
events = Path(sys.argv[1])
state = {"title": "Tray Test Item"}

ITEM_XML = """<node><interface name="org.kde.StatusNotifierItem">
<method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
<method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
<method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
<signal name="NewTitle"/>
<property name="Id" type="s" access="read"/>
<property name="Title" type="s" access="read"/>
<property name="Status" type="s" access="read"/>
<property name="IconName" type="s" access="read"/>
<property name="IconPixmap" type="a(iiay)" access="read"/>
</interface></node>"""

CONTROL_XML = """<node><interface name="org.example.TrayTest">
<method name="Rename"><arg type="s" direction="in"/></method>
<method name="RenameStandard"><arg type="s" direction="in"/></method>
</interface></node>"""

def note(text):
    with open(events, "a") as f:
        f.write(text + "\n")

bus = Gio.bus_get_sync(Gio.BusType.SESSION)
pixmap = bytes([255, 255, 0, 0]) * 16 * 16  # spec ARGB32 network order

def item_call(conn, sender, path, iface, method, params, invocation):
    if method in ("Activate", "SecondaryActivate", "ContextMenu"):
        note(method.lower())
    invocation.return_value(None)

def item_get(conn, sender, path, iface, prop):
    if prop == "Id":
        return GLib.Variant("s", "test")
    if prop == "Title":
        return GLib.Variant("s", state["title"])
    if prop == "Status":
        return GLib.Variant("s", "Active")
    if prop == "IconName":
        return GLib.Variant("s", "folder")
    if prop == "IconPixmap":
        # Damaged/oversized entries are ignored; the valid one is used.
        return GLib.Variant("a(iiay)", [(512, 512, b"\0" * 4), (16, 16, b"\0" * 8), (16, 16, pixmap)])
    return None

def control_call(conn, sender, path, iface, method, params, invocation):
    if method == "Rename":
        state["title"] = params.unpack()[0]
        invocation.return_value(None)
        conn.emit_signal(None, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "PropertiesChanged",
                         GLib.Variant("(sa{sv}as)", ("org.kde.StatusNotifierItem", {"Title": GLib.Variant("s", state["title"])}, [])))
    elif method == "RenameStandard":
        state["title"] = params.unpack()[0]
        invocation.return_value(None)
        conn.emit_signal(None, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "NewTitle",
                         GLib.Variant("()", ()))
    else:
        invocation.return_value(None)

node = Gio.DBusNodeInfo.new_for_xml(ITEM_XML)
bus.register_object("/StatusNotifierItem", node.interfaces[0], item_call, item_get, None)
node = Gio.DBusNodeInfo.new_for_xml(CONTROL_XML)
bus.register_object("/Control", node.interfaces[0], control_call, None, None)

bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
              GLib.Variant("(su)", (NAME, 0)), None, Gio.DBusCallFlags.NONE, 5000, None)
bus.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher",
              "RegisterStatusNotifierItem", GLib.Variant("(s)", (NAME,)), None, Gio.DBusCallFlags.NONE, 5000, None)
GLib.MainLoop().run()
'''


class Shell:
    def __init__(self, program):
        import atspi
        self.atspi = atspi
        self.p = subprocess.Popen([program])
        self.bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
        self.wait("the shell", lambda: any(pid == self.p.pid for _, pid in self.bus.programs()))
        self.wait("the taskbar", lambda: self.shown("Start"))

    def wait(self, what, find, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if found := find():
                    return found
            except Exception:
                pass
            time.sleep(0.1)
        sys.exit(f"not seen: {what}")

    def all(self, name):
        return [n for n in self.bus.tree(self.p.pid, seconds=3).walk()
                if name in n.name and n.has(self.atspi.SHOWING)]

    def shown(self, name):
        return next(iter(self.all(name)), None)


def watcher_property(session, name):
    from gi.repository import GLib
    reply = session.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties",
                              "Get", GLib.Variant("(ss)", ("org.kde.StatusNotifierWatcher", name)),
                              None, 0, 5000, None)
    value = reply.unpack()[0]
    return value.unpack() if hasattr(value, "unpack") else value


def has_watcher(session):
    from gi.repository import GLib
    return session.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
                             GLib.Variant("(s)", ("org.kde.StatusNotifierWatcher",)), None, 0, 5000, None).unpack()[0]


def driver(program, item_script, events):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    from gi.repository import Gio, GLib
    events = Path(events)
    shell = Shell(program)
    session = Gio.bus_get_sync(Gio.BusType.SESSION)
    item = None
    try:
        shell.wait("the StatusNotifierWatcher", lambda: has_watcher(session))
        shell.wait("the watcher host", lambda: watcher_property(session, "IsStatusNotifierHostRegistered") is True)
        assert shell.shown("Tray Test Item") is None, "a tray item is shown before any item registered"
        item = subprocess.Popen([sys.executable, "-B", item_script, str(events)])
        shell.wait("the tray item", lambda: shell.shown("Tray Test Item"))
        shell.wait("the registered item", lambda: "org.kde.StatusNotifierItem.Test" in
                   watcher_property(session, "RegisteredStatusNotifierItems"))
        button = shell.shown("Tray Test Item")
        shell.bus.press(button)
        shell.wait("the item to be activated", lambda: events.exists() and "activate" in events.read_text().splitlines())
        session.call_sync("org.kde.StatusNotifierItem.Test", "/Control", "org.example.TrayTest", "Rename",
                          GLib.Variant("(s)", ("Tray Test Updated",)), None, 0, 5000, None)
        shell.wait("the updated tray item", lambda: shell.shown("Tray Test Updated"))
        # Qt emits NewTitle instead of PropertiesChanged. This path must update
        # the same accessible button, without another item's registration.
        session.call_sync("org.kde.StatusNotifierItem.Test", "/Control", "org.example.TrayTest", "RenameStandard",
                          GLib.Variant("(s)", ("Tray Test Standard Signal",)), None, 0, 5000, None)
        shell.wait("the standard-signal title", lambda: shell.shown("Tray Test Standard Signal"))
        assert shell.shown("Tray Test Updated") is None
        item.terminate()
        item.wait(10)
        item = None
        shell.wait("the tray item to go away", lambda: shell.shown("Tray Test Standard Signal") is None)
        print("tray: the item appears, is pressed, changes its name and goes away", flush=True)
    finally:
        if item:
            item.terminate()
            item.wait(10)
        shell.p.terminate()
        shell.p.wait(10)


if len(sys.argv) == 5 and sys.argv[1] == "--driver":
    sys.exit(driver(*sys.argv[2:]))
if len(sys.argv) != 2:
    sys.exit(__doc__)
build = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as t:
    item = Path(t) / "item.py"
    item.write_text(ITEM)
    events = Path(t) / "events"
    run = subprocess.run([TOP / "tests/mock/run", build, sys.executable, "-B", __file__, "--driver",
                          build / "shell/andesite-shell", item, events], timeout=60)
    sys.exit(run.returncode)
