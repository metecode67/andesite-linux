"""Deterministic mock-only fixtures for Software's simulated runtime install.

All IPC, scheduler ticks, subprocesses, /proc reads and accessibility actions
are faked. The desktop workflow still runs the actual GTK/AT-SPI fixture.
"""
import json
import os
from pathlib import Path
import runpy
import sys
import tempfile
from types import ModuleType, SimpleNamespace as NS
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

TOP = Path(__file__).resolve().parents[2]


def parse_xml(text):
    return NS(interfaces=[NS(name=i.attrib["name"], properties=[
        NS(name=p.attrib["name"], signature=p.attrib["type"]) for p in i.findall("property")])
        for i in ET.fromstring(text).findall("interface")])


class MockJobBus:
    def register_object(self, path, interface, cancel, get, set):
        self.cancel = cancel
        return 1

    def emit_signal(self, *args):
        pass


class Node:
    def __init__(self, name, role="label"):
        self.name, self.role = name, role

    def has(self, *_):
        return True


class RedrawingBus:
    # Model an accessible widget invalidated by a pending store notification.
    def __init__(self, state):
        self.state, self.page = state, "explore"
        self.harbor_pending = self.harbor_seen = False

    programs_from_files = {"Sail": "runtime", "Oars": "runtime32"}  # and the libraries that each needs

    def runtime(self):
        return self.state / self.programs_from_files[self.page]

    def programs(self):
        return [("fixture", 999999)]

    def tree(self, pid, seconds=3):
        assert pid == 999999
        if self.page == "explore":
            nodes = [Node("Programs from Debian 13"), Node("2 programs are in the categories")]
        elif self.page == "search":
            nodes = [Node(x) for x in ("Apps from Debian 13", "Harbor Paint",
                                      "Other Software from Debian 13", "debian-libharbor1")]
        elif self.page == "harbor":
            if self.harbor_pending and not self.harbor_seen:
                self.harbor_seen = True
                nodes = [Node("Cancel", "button")]
            else:
                self.harbor_pending = False
                nodes = [Node("From Debian 13"), Node("Other Packages It Needs"), Node("Install", "button")]
        elif self.page == "broken":
            nodes = [Node("This program cannot be installed"), Node("broken needs systemd")]
        elif self.page in self.programs_from_files:
            nodes = [Node(self.page), Node("Only open programs you trust"), Node("Add to Start", "button")]
            if not self.runtime().exists():
                nodes.append(Node("It needs libraries that are not here yet"))
        elif self.page == "added":
            nodes = [Node(self.added), Node("Remove", "button")]
        else:
            assert self.page == "installed"
            nodes = [Node("Apps"), *map(Node, self.programs_from_files)]
        return NS(walk=lambda: nodes)

    def press(self, node):
        if node.name == "Install":
            self.harbor_pending = True
            return
        assert node.name == "Add to Start"
        if self.harbor_pending and self.runtime().exists():
            # A late store event redraws the page after the old driver
            # touched the runtime marker, invalidating its button reference.
            self.harbor_pending = False
            return
        assert not self.harbor_pending
        assert not self.runtime().exists()
        # Model accepted mock runtime completion, then successful Add.
        self.runtime().touch()
        with (self.state / "adds").open("a") as f:
            f.write(self.page.lower() + "\n")
        self.added, self.page = self.page, "added"

    def software(self, argv):
        assert argv[0] == "andesite-software"
        pages = {
            ("--search", "harbor"): "search",
            ("--details", "debian-harbor"): "harbor",
            ("--details", "debian-broken"): "broken",
            (str(self.state / "Sail.AppImage"),): "Sail",
            (str(self.state / "Oars.AppImage"),): "Oars",
            ("--installed",): "installed",
        }
        self.page = pages[tuple(argv[1:])]


class ForeignFixtureSync(unittest.TestCase):
    def test_mock_marker_only_on_successful_runtime_completion(self):
        ticks = []
        gio = NS(DBusNodeInfo=NS(new_for_xml=parse_xml), BusType=NS(SYSTEM=0),
                 BusNameOwnerFlags=NS(NONE=0), bus_own_name=lambda *args: None)
        glib = NS(Variant=lambda *args: args, MainLoop=lambda: NS(run=lambda: None),
                  timeout_add=lambda _, tick: ticks.append(tick), timeout_add_seconds=lambda *args: None)
        gi, repo = ModuleType("gi"), ModuleType("gi.repository")
        repo.Gio, repo.GLib = gio, glib
        with tempfile.TemporaryDirectory() as temp:
            marker = Path(temp) / "runtime"
            env = dict(MOCK_LIVE="1", MOCK_FAIL="0", MOCK_APPIMAGE_RUNTIME_MARKER=str(marker))
            with patch.dict(os.environ, env), patch.dict(sys.modules, {"gi": gi, "gi.repository": repo}):
                script = runpy.run_path(str(TOP / "tests/mock/andesited-mock"))
            handle = script["handle"]
            g, bus = handle.__globals__, MockJobBus()
            g.update(bus=bus, change=lambda *args, **kwargs: None, emit=lambda *args, **kwargs: None)

            def install(name, *, success=True, cancel=False):
                g["FAIL"] = not success
                self.assertEqual(handle("Packages", "Install", ([name],), "fixture")[0], "o")
                tick = ticks.pop()
                self.assertFalse(marker.exists())
                if cancel:
                    bus.cancel(None, None, None, None, None, None, NS(return_value=lambda _: None))
                    self.assertFalse(tick())
                    self.assertFalse(marker.exists())
                    return
                for _ in range(24):
                    self.assertTrue(tick())
                    self.assertFalse(marker.exists())
                self.assertFalse(tick())

            with patch.dict(os.environ, env):
                install("debian-harbor")
                self.assertFalse(marker.exists())
                install("debian-runtime", cancel=True)
                self.assertFalse(marker.exists())
                install("debian-runtime", success=False)
                self.assertFalse(marker.exists())
                install("debian-runtime")
                self.assertTrue(marker.exists())
                wide = marker.with_name("runtime32")  # 32-bit programs need others
                marker.unlink()
                install("debian-runtime32", success=False)
                self.assertFalse(wide.exists())
                install("debian-runtime32")
                self.assertTrue(wide.exists() and not marker.exists())

    def test_driver_does_not_get_ahead_of_mock_runtime_completion(self):
        with tempfile.TemporaryDirectory() as temp:
            state = Path(temp)
            bus = RedrawingBus(state)
            atspi = ModuleType("atspi")
            atspi.Bus, atspi.SHOWING = lambda _: bus, 25
            driver = runpy.run_path(str(TOP / "tests/software/test_foreign.py"))["driver"]
            clock = iter(range(10000))
            driver.__globals__.update(subprocess=NS(Popen=bus.software),
                                      time=NS(time=lambda: next(clock), sleep=lambda _: None))

            def fake_read(path):
                self.assertEqual(path, Path("/proc/999999/cmdline"))
                return b"andesite-software"

            env = dict(STATE=temp, DBUS_SESSION_BUS_ADDRESS="fixture")
            with patch.dict(sys.modules, {"atspi": atspi}), patch.dict(os.environ, env), \
                    patch.object(Path, "read_bytes", fake_read), patch("os.kill") as kill:
                result = state / "result"
                driver(str(result))
                kill.assert_called_once_with(999999, 15)
            self.assertEqual(json.loads(result.read_text()), "ok")


if __name__ == "__main__":
    unittest.main()
