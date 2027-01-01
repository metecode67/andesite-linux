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
        row, nodes = None, []
        while time.monotonic() < end and row is None:
            try:
                nodes = [n for n in bus.tree(pid, seconds=3).walk() if n.has(atspi.SHOWING)]
                row = next((n for n in nodes if n.role in ("list item", "row", "button")
                            and (ZETA in n.name or any(c.name == ZETA for c in n.walk()))
                            and any(c.name == "Open" and c.role == "button" for c in n.walk())), None)
            except (TimeoutError, GLib.Error):
                pass
            if row is None:
                time.sleep(0.1)
        assert row is not None, (phase, [str(n) for n in nodes])
        bus.press(row)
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
