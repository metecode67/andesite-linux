"""A stand-in for iwd: one adapter and four networks. Prints a line for each connection attempt.
While the file named by the second argument exists, it takes a second to forget a network."""
import os
import sys
import time

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

I = "net.connman.iwd"  # noqa: E741
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(sys.argv[1])
objects, agent = {}, []


class Err(dbus.DBusException):
    def __init__(self, name):
        super().__init__(name)
        self._dbus_error_name = I + "." + name


class Obj(dbus.service.Object):
    def __init__(self, path, ifaces):
        super().__init__(bus, path)
        self.path, self.ifaces = path, ifaces
        objects[path] = self
        if "/" in objects:
            objects["/"].InterfacesAdded(path, ifaces)

    def drop(self):
        del objects[self.path]
        objects["/"].InterfacesRemoved(self.path, list(self.ifaces))
        self.remove_from_connection()

    def change(self, iface, **kv):
        gone = [k for k, v in kv.items() if v is None]
        for k in gone:
            self.ifaces[iface].pop(k, None)
        new = {k: v for k, v in kv.items() if v is not None}
        self.ifaces[iface].update(new)
        self.PropertiesChanged(iface, new, gone)

    @dbus.service.signal("org.freedesktop.DBus.Properties", "sa{sv}as")
    def PropertiesChanged(self, a, b, c): pass

    @dbus.service.method("org.freedesktop.DBus.Properties", "ssv")
    def Set(self, iface, name, value):
        self.change(iface, **{name: value})
        if name == "Powered":
            if value:
                self.ifaces[I + ".Station"] = station()
                objects["/"].InterfacesAdded(self.path, {I + ".Station": station()})
            else:
                del self.ifaces[I + ".Station"]
                objects["/"].InterfacesRemoved(self.path, [I + ".Station"])


class Root(Obj):
    @dbus.service.method("org.freedesktop.DBus.ObjectManager", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        return {p: o.ifaces for p, o in objects.items() if p != "/"}

    @dbus.service.signal("org.freedesktop.DBus.ObjectManager", "oa{sa{sv}}")
    def InterfacesAdded(self, a, b): pass

    @dbus.service.signal("org.freedesktop.DBus.ObjectManager", "oas")
    def InterfacesRemoved(self, a, b): pass


class Manager(dbus.service.Object):
    @dbus.service.method(I + ".AgentManager", "o", sender_keyword="sender")
    def RegisterAgent(self, path, sender=None):
        agent[:] = [(sender, path)]


def station():
    return {"State": "disconnected", "Scanning": False}


class Device(Obj):
    @dbus.service.method(I + ".Station")
    def Scan(self):
        self.change(I + ".Station", Scanning=True)
        GLib.timeout_add(100, lambda: self.change(I + ".Station", Scanning=False))

    @dbus.service.method(I + ".Station", out_signature="a(on)")
    def GetOrderedNetworks(self):
        return [(o.path, o.signal) for o in objects.values() if isinstance(o, Network) and o.listed]

    @dbus.service.method(I + ".Station")
    def Disconnect(self):
        if self.ifaces[I + ".Station"]["State"] == "disconnected":
            raise Err("NotConnected")
        objects[self.ifaces[I + ".Station"]["ConnectedNetwork"]].change(I + ".Network", Connected=False)
        self.change(I + ".Station", State="disconnected", ConnectedNetwork=None)

    @dbus.service.method(I + ".Station", "s", async_callbacks=("ok", "fail"))
    def ConnectHiddenNetwork(self, name, ok, fail):
        if name != "Hidden":
            fail(Err("NotFound"))
            return
        net = Network("hidden", name, "psk", -8500, "hidden password")
        net.listed = False

        def not_joined(e):
            net.drop()
            fail(e)
        net.connect(ok, not_joined)


class Network(Obj):
    def __init__(self, n, name, kind, signal, password=None):
        self.signal, self.password, self.listed = signal, password, True
        super().__init__(f"/net/connman/iwd/0/3/net{n}", {I + ".Network": {
            "Name": name, "Type": kind, "Connected": False, "Device": dbus.ObjectPath("/net/connman/iwd/0/3")}})

    def connect(self, ok, fail):
        me = self.ifaces[I + ".Network"]

        def joined():
            if "KnownNetwork" not in me:
                k = Known("/net/connman/iwd/known_" + self.path[-1], me["Name"], me["Type"], self)
                self.change(I + ".Network", KnownNetwork=dbus.ObjectPath(k.path))
            self.change(I + ".Network", Connected=True)
            objects["/net/connman/iwd/0/3"].change(I + ".Station", State="connected", ConnectedNetwork=dbus.ObjectPath(self.path))
            ok()

        def passphrase(p):
            print("passphrase", p, flush=True)
            joined() if p == self.password else fail(Err("Failed"))
        if self.password and "KnownNetwork" not in me:
            dbus.Interface(bus.get_object(*agent[0], introspect=False), I + ".Agent").RequestPassphrase(
                dbus.ObjectPath(self.path), reply_handler=passphrase, error_handler=lambda e: fail(Err("Aborted")))
        else:
            joined()

    @dbus.service.method(I + ".Network", async_callbacks=("ok", "fail"))
    def Connect(self, ok, fail):
        self.connect(ok, fail)


class Known(Obj):
    def __init__(self, path, name, kind, net):
        self.net = net
        super().__init__(path, {I + ".KnownNetwork": {"Name": name, "Type": kind}})

    @dbus.service.method(I + ".KnownNetwork")
    def Forget(self):
        if os.path.exists(sys.argv[2]):
            time.sleep(1)
        self.net.change(I + ".Network", KnownNetwork=None)
        self.drop()


Root("/", {})
Manager(bus, "/net/connman/iwd")
Device("/net/connman/iwd/0/3", {I + ".Device": {"Name": "wlan0", "Powered": True}, I + ".Station": station()})
Network(1, "Home", "psk", -4500, "correct horse")
Network(2, "Café", "open", -7000)
Network(3, "Uni", "8021x", -8000)
Network(4, "Evil\nName", "open", -8800)
name = dbus.service.BusName(I, bus)
GLib.MainLoop().run()
