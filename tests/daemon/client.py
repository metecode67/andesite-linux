"""One bus connection that does what it is told on standard input. Run as the user it stands for."""
import json
import sys

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib  # noqa: E402

address = sys.argv[1]
NAME, PATH = "org.andesite.System1", "/org/andesite/System1"
bus = Gio.DBusConnection.new_for_address_sync(
    address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
signals = []
bus.signal_subscribe(NAME, None, None, None, None, 0,
                     lambda c, s, path, iface, sig, v: signals.append([path, iface.split(".")[-1], sig, v.unpack()]))


def reply(x):
    print(json.dumps(x, default=lambda o: list(o)), flush=True)


def conv(sig, x):
    if sig == "a{sv}":
        return {k: GLib.Variant(*t) for k, t in x.items()}
    return bytes.fromhex(x) if sig == "ay" else x


def pump(seconds=0.0):
    ctx = GLib.MainContext.default()
    end = GLib.get_monotonic_time() + seconds * 1e6
    while ctx.pending() or GLib.get_monotonic_time() < end:
        ctx.iteration(False)
        GLib.usleep(2000)


reply(bus.get_unique_name())
for line in sys.stdin:
    op, *a = json.loads(line)
    try:
        if op == "call":
            path, iface, method, sig, args = a
            params = None
            if sig:
                types, rest = [], sig.strip("()")
                while rest:
                    n = next(i for i in range(1, len(rest) + 1) if GLib.VariantType.string_is_valid(rest[:i]))
                    types.append(rest[:n])
                    rest = rest[n:]
                params = GLib.Variant(sig, tuple(conv(t, x) for t, x in zip(types, args)))
            v = bus.call_sync(NAME, path or PATH, NAME + "." + iface, method, params, None, 0, 60000, None)
            reply(["ok", v.unpack()])
        elif op == "get":
            path, iface, prop = a
            v = bus.call_sync(NAME, path or PATH, "org.freedesktop.DBus.Properties", "Get",
                              GLib.Variant("(ss)", (NAME + "." + iface, prop)), None, 0, 10000, None)
            reply(["ok", v.unpack()[0]])
        elif op == "signals":
            pump(a[0])
            reply(["ok", signals[:]])
            signals.clear()
    except GLib.Error as e:
        name = Gio.DBusError.get_remote_error(e) or "local"
        Gio.DBusError.strip_remote_error(e)
        reply(["error", name.split(".")[-1], e.message])
