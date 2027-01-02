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
    if sig == "ay":
        # Construct even a large icon in one operation. The generic variant
        # constructor would build a separate Python object for each byte.
        data = GLib.Bytes.new(bytes.fromhex(x))
        return GLib.Variant.new_from_bytes(GLib.VariantType.new("ay"), data, True)
    if sig == "a{sv}":
        x = {k: GLib.Variant(*t) for k, t in x.items()}
    return GLib.Variant(sig, x)


def start(name, kind, x11=""):
    """Programs.Start with a file descriptor: the end of a socket, or something else."""
    import os
    import socket
    here, there = socket.socketpair() if kind == "socket" else (None, open(os.devnull))
    fds = Gio.UnixFDList.new()
    at = fds.append(there.fileno())
    there.close()
    bus.call_with_unix_fd_list_sync(NAME, PATH, NAME + ".Programs", "Start", GLib.Variant("(shs)", (name, at, x11)), None, 0, 60000, fds, None)
    here.settimeout(10)
    return here.recv(1000).decode()


def pump(seconds=0.0):
    ctx = GLib.MainContext.default()
    end = GLib.get_monotonic_time() + seconds * 1e6
    while ctx.pending() or GLib.get_monotonic_time() < end:
        ctx.iteration(False)
        GLib.usleep(2000)


def error_reply(e):
    name = Gio.DBusError.get_remote_error(e) or "local"
    Gio.DBusError.strip_remote_error(e)
    return ["error", name.split(".")[-1], e.message]


def batch(iface, method, sig, rows):
    """Send a group in order on this connection; record replies by request, not arrival."""
    loop = GLib.MainLoop()
    left = len(rows)
    answers = [None] * left

    def done(conn, result, i):
        nonlocal left
        try:
            answers[i] = ["ok", conn.call_finish(result).unpack()]
        except GLib.Error as e:
            answers[i] = error_reply(e)
        left -= 1
        if not left:
            loop.quit()

    for i, args in enumerate(rows):
        bus.call(NAME, PATH, NAME + "." + iface, method, GLib.Variant(sig, tuple(args)),
                 None, 0, 60000, None, done, i)
    if rows:
        loop.run()
    return answers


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
                params = GLib.Variant.new_tuple(*(conv(t, x) for t, x in zip(types, args, strict=True)))
            v = bus.call_sync(NAME, path or PATH, NAME + "." + iface, method, params, None, 0, 60000, None)
            reply(["ok", v.unpack()])
        elif op == "batch":
            reply(["ok", batch(*a)])
        elif op == "start":
            reply(["ok", start(*a)])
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
        reply(error_reply(e))
