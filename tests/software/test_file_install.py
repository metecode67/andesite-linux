#!/usr/bin/env python3
"""A failed local package installation must leave Software's file page usable.

usage: test_file_install.py BUILD    (BUILD is a src/shell build directory)

Needs labwc, dbus-daemon, at-spi2-core and Python with GObject bindings, like
tests/accessibility. The mock daemon is told to fail the install job.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]


def driver(result, check_enable=False):
    """Run on the private desktop: open a qpk, install it, and inspect the failure page."""
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    from gi.repository import Gio, GLib  # noqa: F401 (atspi imports them)
    import atspi

    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])

    def app_pid():
        for _ref, pid in bus.programs():
            try:
                cmd = Path(f"/proc/{pid}/cmdline").read_bytes()
            except OSError:
                continue
            if b"andesite-software" in cmd:
                return pid
        return None

    def showing(tree):
        return [n for n in tree.walk() if n.has(atspi.SHOWING)]

    def button(tree, name):
        return next((n for n in showing(tree) if n.role == "button" and n.name == name), None)

    pid = None
    end = time.time() + 10
    while time.time() < end and not pid:
        pid = app_pid()
        if not pid:
            time.sleep(0.1)
    out = {"ok": False, "install": False, "started": False, "returned": False, "forbidden": []}
    if not pid:
        Path(result).write_text(json.dumps(out))
        return 1
    try:
        if check_enable:
            # No optional package or network required. Never accept the prompt.
            for step in ("open", "cancel", "back"):
                end = time.monotonic() + 8
                while time.monotonic() < end:
                    try:
                        tree = bus.tree(pid, seconds=3)
                    except TimeoutError:
                        continue
                    other = button(tree, "Other Distributions")
                    enable = button(tree, "Enable")
                    cancel = button(tree, "Cancel")
                    if step == "open" and other and not enable:
                        bus.press(other)
                        break
                    if step == "cancel" and enable and cancel:
                        bus.press(cancel)
                        break
                    if step == "back" and other and not enable:
                        break
                    time.sleep(0.1)
                else:
                    Path(result).write_text(json.dumps({"ok": False, "step": step}))
                    return 1
            Path(result).write_text(json.dumps({"ok": True}))
            return 0
        tree = None
        end = time.time() + 10
        while time.time() < end:
            try:
                tree = bus.tree(pid, seconds=3)
                if button(tree, "Install"):
                    break
            except TimeoutError:
                pass
            time.sleep(0.15)
        install = button(tree, "Install") if tree else None
        out["install"] = bool(install)
        if install:
            bus.press(install)
            end = time.time() + 8
            while time.time() < end:
                time.sleep(0.1)
                try:
                    tree = bus.tree(pid, seconds=3)
                except TimeoutError:
                    continue
                if button(tree, "Cancel"):
                    out["started"] = True
                    break
            end = time.time() + 12
            while out["started"] and time.time() < end:
                time.sleep(0.15)
                try:
                    tree = bus.tree(pid, seconds=3)
                except TimeoutError:
                    continue
                back = button(tree, "Install")
                if back and not button(tree, "Cancel"):
                    out["returned"] = True
                    time.sleep(0.3)
                    tree = bus.tree(pid, seconds=3)
                    break
        texts = [n.name for n in showing(tree) if n.name] if tree else []
        out["forbidden"] = [t for t in texts if "Not Available" in t or "Cannot Be Installed" in t or "no such package" in t]
        out["ok"] = bool(out["install"] and out["started"] and out["returned"] and not out["forbidden"])
        Path(result).write_text(json.dumps(out))
        return 0 if out["ok"] else 2
    finally:
        try:
            os.kill(pid, 15)
        except OSError:
            pass


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "--driver":
        return driver(sys.argv[2], "--check-enable" in sys.argv[3:])
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    build = Path(sys.argv[1]).resolve()
    app = build / "software/andesite-software"
    if not app.is_file():
        print(f"no {app}; build src/shell first", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="andesite-software-test.") as temp:
        temp = Path(temp)
        bindir, result = temp / "bin", temp / "result"
        bindir.mkdir()
        quarry = bindir / "quarry"
        quarry.write_text("#!/bin/sh\nprintf 'name = harbortest\\nversion = 1.0-1\\nsize = 18\\nsummary = test\\n'\n")
        quarry.chmod(0o755)
        qpk = temp / "harbortest-1.0-1.x86_64.qpk"
        qpk.write_bytes(b"test fixture\n")
        env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", MOCK_LIVE="1", MOCK_FAIL="1",
                   NO_AT_BRIDGE="0", SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app), str(qpk)],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=45)
        try:
            outcome = json.loads(result.read_text())
        except (OSError, ValueError):
            print(f"driver did not finish\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
        if not outcome["ok"]:
            print(f"failed: {outcome}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
        if not Path("/usr/bin/andesite-cross").exists():
            prompt = temp / "enable-result"
            env["SHELL_CMD"] = f"{sys.executable} -B {Path(__file__).resolve()} --driver {prompt} --check-enable"
            run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app)],
                                 cwd=TOP, env=env, text=True, capture_output=True, timeout=50)
            if not prompt.exists() or not json.loads(prompt.read_text())["ok"]:
                stage = prompt.read_text() if prompt.exists() else "no result"
                print(f"compatibility prompt failed: {stage}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
                return 1
            print("software compatibility opt-in and cancel passed")
    print("software file installation test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
