"""Programs as a screen reader gets them: the accessible objects on the AT-SPI bus."""
import time

from gi.repository import Gio, GLib

ACCESSIBLE = "org.a11y.atspi.Accessible"
REGISTRY = ("org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root")
# Bits of the state of an object, from atspi-constants.h.
CHECKED, FOCUSABLE, FOCUSED, SENSITIVE, SHOWING, VISIBLE = 4, 11, 12, 24, 25, 30


class Node:
    def __init__(self, bus, ref, depth=0):
        self.ref, self.depth = ref, depth
        self.role = bus.ask(ref, "GetRoleName")
        self.name, self.description = bus.get(ref, "Name"), bus.get(ref, "Description")
        low, high = bus.ask(ref, "GetState")
        self.state = low | high << 32
        self.children = [Node(bus, c, depth + 1) for c in bus.ask(ref, "GetChildren") if c[1] != "/org/a11y/atspi/null"]

    def has(self, *bits):
        return all(self.state >> b & 1 for b in bits)

    def walk(self):
        yield self
        for c in self.children:
            yield from c.walk()

    def find(self, role, name):
        return next(n for n in self.walk() if n.role == role and name in n.name)

    def text(self):
        """The names in it, which say something about an object that has none."""
        return " / ".join(n.name for n in self.walk() if n.name)

    def __str__(self):
        marks = "".join(m for m, bit in (("f", FOCUSABLE), ("F", FOCUSED), ("s", SHOWING)) if self.has(bit))
        return f"{'  ' * self.depth}{self.role}{f' [{marks}]' if marks else ''} {self.name!r}" + \
            (f" ({self.description})" if self.description and self.description != self.name else "")


class Bus:
    def __init__(self, session):
        address = Gio.DBusConnection.new_for_address_sync(session, CLIENT, None, None).call_sync(
            "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress", None, None, 0, 10000, None).unpack()[0]
        self.c = Gio.DBusConnection.new_for_address_sync(address, CLIENT, None, None)
        self.said = []  # what programs asked to have spoken
        self.c.signal_subscribe(None, "org.a11y.atspi.Event.Object", "Announcement", None, None, Gio.DBusSignalFlags.NONE,
                                lambda *a: self.said.append(a[5].unpack()[3]))

    def ask(self, ref, method, interface=ACCESSIBLE, args=None):
        r = self.c.call_sync(ref[0], ref[1], interface, method, args, None, 0, 5000, None).unpack()
        return r[0]

    def get(self, ref, name, interface=ACCESSIBLE):
        return self.ask(ref, "Get", "org.freedesktop.DBus.Properties", GLib.Variant("(ss)", (interface, name)))

    def hears(self, text, seconds=5):
        """Whether this is said, or was since the last time we asked."""
        end = time.time() + seconds
        while not any(text in s for s in self.said) and time.time() < end:
            GLib.MainContext.default().iteration(False) or time.sleep(0.05)
        heard, self.said = any(text in s for s in self.said), []
        return heard

    def press(self, node):
        self.ask(node.ref, "DoAction", "org.a11y.atspi.Action", GLib.Variant("(i)", (0,)))

    def type(self, node, text):
        self.ask(node.ref, "SetTextContents", "org.a11y.atspi.EditableText", GLib.Variant("(s)", (text,)))

    def programs(self):
        """(object, process ID) of every program."""
        return [(ref, self.c.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                                       GLib.Variant("(s)", (ref[0],)), None, 0, 5000, None).unpack()[0]) for ref in self.ask(REGISTRY, "GetChildren")]

    def tree(self, pid, seconds=12):
        """What the program shows, once two looks at it give the same. Some never do, such as a list of processes."""
        end, before, last = time.time() + seconds, None, None
        while time.time() < end:
            try:
                ref = next((r for r, p in self.programs() if p == pid), None)
                node = Node(self, ref) if ref else None
            except GLib.Error:  # it changed while we looked
                node = None
            now = "\n".join(map(str, node.walk())) if node and node.children else None
            if now and now == before:
                return node
            before, last = now, node if now else last
            time.sleep(0.3)
        if not last:
            raise TimeoutError("no window")
        return last


CLIENT = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
