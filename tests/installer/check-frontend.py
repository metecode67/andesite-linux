"""Run the GTK installer against a fake backend in a private display and bus."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

TOP = Path(__file__).resolve().parents[2]

# The progress page is reached via the existing setup preview switch. It
# must rescan disks after failure, even if the backend printed DONE first;
# a successful backend must reach the done page without rescanning.
BACKEND = r"""#!/bin/sh
set -eu
case "$1" in
--disks)
    printf '/dev/test\t8589934592\tTest disk\t\n'
    touch "$RESCANNED"
    ;;
--answers)
    cat >/dev/null
    printf 'PROGRESS 30 Testing\n%s\n' "$RESPONSE"
    exit "$STATUS"
    ;;
*) exit 2 ;;
esac
"""


def make_backend(tmp, response, status):
    backend = Path(tmp) / "installer-test"
    backend.write_text(BACKEND)
    backend.chmod(0o755)
    return backend, Path(tmp) / "rescanned"


def environment(build, backend, marker, response, status, accessibility=False):
    env = dict(os.environ, ANDESITE_INSTALL=str(backend), ANDESITE_SETUP_PAGE="progress",
               RESCANNED=str(marker), RESPONSE=response, STATUS=str(status),
               GSETTINGS_SCHEMA_DIR=str(build / "data"), GSETTINGS_BACKEND="memory",
               G_DEBUG="fatal-criticals", GSK_RENDERER="cairo")
    if accessibility:
        env.pop("GTK_A11Y", None)
        env["NO_AT_BRIDGE"] = "0"
    else:
        env["GTK_A11Y"] = "none"
    return env


def stop(app):
    app.terminate()
    try:
        app.wait(timeout=5)
    except subprocess.TimeoutExpired:
        app.kill()


def check_failure(build, response, status):
    with tempfile.TemporaryDirectory() as tmp:
        backend, marker = make_backend(tmp, response, status)
        env = environment(build, backend, marker, response, status)
        with subprocess.Popen([build / "setup/andesite-installer"], env=env) as app:
            try:
                deadline = time.monotonic() + 15
                while not marker.exists():
                    if app.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError(f"no disk rescan after {response!r} and exit {status}")
                    time.sleep(0.05)
            finally:
                stop(app)
        print(f"Rescanned after {response!r} and exit {status}")


def check_success(build):
    with tempfile.TemporaryDirectory() as tmp:
        backend, marker = make_backend(tmp, "DONE", 0)
        env = environment(build, backend, marker, "DONE", 0, accessibility=True)
        with subprocess.Popen([build / "setup/andesite-installer"], env=env) as app:
            try:
                sys.path.insert(0, str(TOP / "tests/accessibility"))
                from gi.repository import GLib
                import atspi

                bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
                deadline = time.monotonic() + 15
                tree = None
                while time.monotonic() < deadline:
                    if app.poll() is not None:
                        raise RuntimeError(f"installer exited with {app.returncode} before the done page")
                    try:
                        tree = bus.tree(app.pid, seconds=2)
                    except (GLib.Error, TimeoutError):
                        tree = None
                    if tree:
                        showing = [n for n in tree.walk() if n.has(atspi.SHOWING)]
                        buttons = {n.name for n in showing if n.role == "button"}
                        if {"Restart now", "Keep trying it out"} <= buttons:
                            break
                    time.sleep(0.1)
                else:
                    shown = "\n".join(map(str, tree.walk())) if tree else "(no accessible tree)"
                    raise RuntimeError(f"the done controls did not appear\n{shown}")
                showing = [n for n in tree.walk() if n.has(atspi.SHOWING)]
                labels = {n.name for n in showing if n.role == "label"}
                buttons = {n.name for n in showing if n.role == "button"}
                if "Andesite is installed" not in labels or "Remove the medium when the computer restarts." not in labels:
                    raise AssertionError(f"the done page text is missing: {sorted(labels)}")
                for name in ("Restart now", "Keep trying it out"):
                    button = next(n for n in showing if n.role == "button" and n.name == name)
                    if not button.has(atspi.SENSITIVE):
                        raise AssertionError(f"{name} is not sensitive")
                if "Back" in buttons or "Next" in buttons:
                    raise AssertionError("the progress wizard controls stayed on the done page")
                alerts = [n.name for n in showing
                          if n.role in ("alert", "alert dialog")
                          or "The installation did not finish" in n.name
                          or "stopped before confirming" in n.name]
                if alerts:
                    raise AssertionError(f"the success path showed a failure dialog: {alerts}")
                if marker.exists():
                    raise AssertionError("a successful install rescanned disks")
                time.sleep(0.5)
                if marker.exists():
                    raise AssertionError("a successful install rescanned disks after reaching the done page")
                if app.poll() is not None:
                    raise RuntimeError(f"installer exited after the done page with {app.returncode}")
            finally:
                stop(app)
        print("Showed the done page without rescan after 'DONE' and exit 0")


if __name__ == "__main__":
    build = Path(sys.argv[1]).resolve()
    for line, rc in (("DONE", 1), ("ERROR Could not install", 0), ("PROGRESS 95 Finishing", 0)):
        check_failure(build, line, rc)
    check_success(build)
