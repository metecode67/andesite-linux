#!/usr/bin/env python3
"""Two installed desktop entries in one synthetic Debian package retain their identity.

usage: test_app_identity.py BUILD (BUILD is a src/shell build directory)
Runs only the mock daemon, inert helpers and generated desktop launchers in a
private headless session. The launchers record which entry was clicked.
"""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

TOP = Path(__file__).resolve().parents[2]
PACKAGE = "debian-fixture-suite"
ALPHA, ZETA = "Alpha Fixture Suite", "Zeta Fixture Suite"


def mock_key(key):
    # Only send a key to tests/mock/run's own headless compositor, never to an
    # inherited desktop. The driver can be invoked separately, so check here.
    runtime = Path(os.environ.get("XDG_RUNTIME_DIR", ""))
    display = os.environ.get("WAYLAND_DISPLAY", "")
    assert (key in ("Tab", "Return") and os.environ.get("WLR_BACKENDS") == "headless"
            and runtime.name == "run" and runtime.parent.parent == Path("/tmp")
            and runtime.parent.name.startswith("andesite-mock.")
            and display.startswith("wayland-") and Path(display).name == display
            and (runtime / display).is_socket()
            and not os.environ.get("WAYLAND_SOCKET")
            and os.environ.get("DBUS_SESSION_BUS_ADDRESS") == f"unix:path={runtime}/session"
            and os.environ.get("DBUS_SYSTEM_BUS_ADDRESS") == f"unix:path={runtime}/system"), \
        "row activation requires the private mock compositor"
    subprocess.run(["wtype", "-k", key], check=True, timeout=8)


def nodes_by_ref(nodes):
    # AT-SPI can expose a widget through more than one traversal path. The
    # bus name and object path identify one object, not its displayed name.
    unique = {}
    for node in nodes:
        previous = unique.get(node.ref)
        if previous is not None:
            assert ((node.role, node.name, node.state, [c.ref for c in node.children])
                    == (previous.role, previous.name, previous.state, [c.ref for c in previous.children])), \
                ("inconsistent repeated accessible object", node.ref, node.role, node.name)
        else:
            unique[node.ref] = node
    return list(unique.values())


def one_node(nodes, description):
    unique = nodes_by_ref(nodes)
    assert len(unique) <= 1, ("ambiguous " + description, [(n.ref, n.role, n.name) for n in unique])
    return unique[0] if unique else None


def selected_installed_row(tree, atspi, parent_of):
    # The desktop's AdwViewStack exposes named panel objects even for other
    # tabs. GtkAT-SPI SHOWING alone does not identify the Installed tab.
    panel = one_node((n for n in tree.walk() if n.role == "panel" and n.name == "Installed"
                      and n.has(atspi.SHOWING)), "Installed panel")
    if panel is None:
        return None
    group = one_node((n for n in panel.walk() if n.role == "grouping" and n.name == "Apps"
                      and n.has(atspi.SHOWING)), "Installed Apps group")
    if group is None:
        return None
    apps = one_node((n for n in group.walk() if n.role in ("list", "list box")
                     and n.has(atspi.SHOWING)), "Installed Apps list")
    if apps is None:
        return None

    def row_for(name):
        matches = [n for n in apps.children if n.role in ("list item", "row") and n.has(atspi.SHOWING)
                   and (n.name == name or any(c.name == name for c in n.walk()))
                   and any(c.name == "Open" and c.role == "button" for c in n.walk())]
        row = one_node(matches, name + " row under Installed Apps")
        if row is not None:
            assert tuple(parent_of(row.ref)) == apps.ref, ("row is not a child of Installed Apps", row.ref, apps.ref)
        return row

    # Both generated fixture entries must be siblings of the canonical list.
    alpha, zeta = row_for(ALPHA), row_for(ZETA)
    return zeta if alpha is not None else None


def row_paths(tree):
    # Only the generated row and ancestor metadata are useful in a failed
    # fixture. Include object refs, so repeated objects and distinct rows
    # cannot be mistaken for one another in the hosted log.
    paths = []
    def visit(node, path):
        chain = path + [(node.ref, node.role, node.name)]
        if node.role in ("list item", "row") and (node.name == ZETA or any(c.name == ZETA for c in node.walk())):
            paths.append(chain)
        for child in node.children:
            visit(child, chain)
    visit(tree, [])
    return paths


def activate_installed_row(bus, pid, atspi, row, launches, expected):
    # A GtkListBoxRow is keyboard-activatable, but GTK's AT-SPI Component
    # GrabFocus and Action index 0 are not supported for this row. Walk the
    # actual Tab order, proving focus is on the row itself rather than its
    # Open button; the latter would launch an app without opening details.
    target = row.ref
    tree = bus.tree(pid, seconds=3)
    focusable = {n.ref for n in tree.walk() if n.has(atspi.FOCUSABLE)}
    assert target in focusable, "selected installed row is not focusable"
    visited = set()
    trail = []
    while True:
        nodes = [n for n in tree.walk() if n.has(atspi.SHOWING)]
        assert any(n.ref == target for n in nodes), "selected installed row disappeared"
        focused = nodes_by_ref(n for n in nodes if n.has(atspi.FOCUSED))
        state = tuple(n.ref for n in focused)
        trail.append([(n.role, n.name) for n in focused])
        assert launches() == expected, "focus traversal must not launch an app"
        assert len(focused) <= 1, ("ambiguous focused object", trail)
        if state == (target,):
            # Every presentation of this same object must agree it is focused.
            selected = one_node((n for n in nodes if n.ref == target), "focused Installed row")
            assert selected is not None and selected.has(atspi.FOCUSED) and selected.role in ("list item", "row"), \
                ("wrong focused widget", trail)
            mock_key("Return")
            return
        assert state not in visited and len(visited) <= len(focusable), \
            ("selected row not reached in the Tab order", trail)
        visited.add(state)
        mock_key("Tab")
        tree = bus.tree(pid, seconds=3)


def driver(result):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import atspi
    from gi.repository import GLib

    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
    marker = Path(os.environ["STATE"]) / "launches"
    pid = None
    expected = []
    phase = "find Software"

    def software(*args):
        subprocess.run(["andesite-software", *args], check=True, timeout=8)

    def see(*wanted, role=None, seconds=15):
        end = time.monotonic() + seconds
        nodes = []
        while time.monotonic() < end:
            try:
                nodes = [n for n in bus.tree(pid, seconds=3).walk() if n.has(atspi.SHOWING)]
                matches = [n for n in nodes if n.name == wanted[-1] and role in (None, n.role)]
                if matches and all(any(w in n.name for n in nodes) for w in wanted):
                    return matches[0]
            except (TimeoutError, GLib.Error):
                pass
            time.sleep(0.1)
        raise AssertionError(f"{phase}: {wanted} not visible; {[str(n) for n in nodes]}")

    def launches():
        return marker.read_text().splitlines() if marker.exists() else []

    def activate(name, slug):
        # No launcher must run merely by entering a card/detail page.
        description = f"{name.split()[0]} fixture description"
        open_button = see(name, description, "Remove", "Open", role="button")
        assert launches() == expected, (phase, launches(), expected)
        bus.press(open_button)
        expected.append(slug)
        end = time.monotonic() + 5
        while time.monotonic() < end and launches() == expected[:-1]:
            time.sleep(0.05)
        assert launches() == expected, (phase, launches(), expected)

    try:
        end = time.monotonic() + 15
        while time.monotonic() < end and pid is None:
            for _, p in bus.programs():
                try:
                    if b"andesite-software" in Path(f"/proc/{p}/cmdline").read_bytes():
                        pid = p
                        break
                except OSError:
                    pass
            if pid is None:
                time.sleep(0.1)
        assert pid is not None
        phase = "search card for the second app"
        software("--search", "Fixture Suite")
        bus.press(see(ALPHA, ZETA, role="button"))
        activate(ZETA, "zeta")

        phase = "package-only details still select first app"
        software("--details", PACKAGE)
        activate(ALPHA, "alpha")

        phase = "desktop-ID deep link for the second app"
        software("andesite-software:info?app=org.andesite.FixtureSuite.zeta.desktop")
        activate(ZETA, "zeta")

        phase = "installed row retains the second app"
        software("andesite-software:installed")
        # The list row itself opens its details, unlike its Open suffix.
        end = time.monotonic() + 15
        row, tree = None, None
        while time.monotonic() < end and row is None:
            try:
                tree = bus.tree(pid, seconds=3)
                row = selected_installed_row(tree, atspi, lambda ref: bus.get(ref, "Parent"))
            except AssertionError as error:
                raise AssertionError(str(error), row_paths(tree)) from error
            except (TimeoutError, GLib.Error):
                pass
            if row is None:
                time.sleep(0.1)
        assert row is not None, (phase, row_paths(tree) if tree else [])
        activate_installed_row(bus, pid, atspi, row, launches, expected)
        activate(ZETA, "zeta")
        Path(result).write_text(json.dumps({"ok": True, "launches": expected}))
    except Exception as error:
        Path(result).write_text(json.dumps({"ok": False, "phase": phase, "error": str(error)}))
    finally:
        if pid is not None:
            # This is the Software process on tests/mock/run's private AT-SPI bus.
            try:
                os.kill(pid, signal.SIGTERM)
            except ProcessLookupError:
                pass


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--driver":
        driver(sys.argv[2])
        return
    build = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="andesite-app-identity-") as raw:
        state = Path(raw)
        home = state / "home"
        desktop = home / ".local/share/applications"
        desktop.mkdir(parents=True)
        launcher = state / "record-launch"
        launcher.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "$STATE/launches"\n')
        launcher.chmod(0o755)
        for slug in ("alpha", "zeta"):
            (desktop / f"org.andesite.FixtureSuite.{slug}.desktop").write_text(
                f"[Desktop Entry]\nType=Application\nName={slug.title()} Fixture Suite\nExec={launcher} {slug}\n")
        # Even if this test is run on a machine with the optional helpers, no
        # actual foreign package/AppImage command may run.
        helper = state / "quarry-debian"
        helper.write_text("#!/bin/sh\n[ \"$2\" != apps ] || printf 'source\\tDebian fixture\\n'\n")
        helper.chmod(0o755)
        helper = state / "andesite-appimage"
        helper.write_text("#!/bin/sh\n[ \"$2\" = list ]\n")
        helper.chmod(0o755)
        result = state / "result.json"
        env = dict(os.environ, PATH=f"{state}:{os.environ['PATH']}", STATE=str(state),
                   MOCK_LIVE="1", MOCK_HOME=str(home), MOCK_APP_IDENTITY="1", NO_AT_BRIDGE="0",
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build),
                              str(build / "software/andesite-software")], cwd=TOP, env=env,
                             text=True, capture_output=True, timeout=120)
        outcome = json.loads(result.read_text()) if result.exists() else {}
        if outcome != {"ok": True, "launches": ["zeta", "alpha", "zeta", "zeta"]}:
            sys.exit(f"{outcome}\n{run.stdout}\n{run.stderr}")
    print("Software multi-app desktop identity: passed")


if __name__ == "__main__":
    main()
