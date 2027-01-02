#!/usr/bin/env python3
"""Local package installation must keep Software's file page usable, and show the package after success.

usage: test_file_install.py BUILD    (BUILD is a src/shell build directory)

Needs labwc, dbus-daemon, at-spi2-core and Python with GObject bindings, like
tests/accessibility. The mock daemon is told to fail the install job for the
recovery case; the success case runs without MOCK_FAIL and the quarry stub names
an existing, installed mock package so the page can show its app afterwards.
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


def driver(result):
    """Run on the private desktop: open a qpk, install it, and inspect the resulting page."""
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    from gi.repository import Gio, GLib  # noqa: F401 (atspi imports them)
    import atspi

    success = os.environ.get("EXPECT_SUCCESS") == "1"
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

    def get_tree(pid):
        try:
            return bus.tree(pid, seconds=3)
        except TimeoutError:
            return None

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
        tree = None
        end = time.time() + 10
        while time.time() < end:
            tree = get_tree(pid)
            if tree and button(tree, "Install"):
                break
            time.sleep(0.15)
        install = button(tree, "Install") if tree else None
        out["install"] = bool(install)
        if install:
            bus.press(install)
            end = time.time() + 8
            while time.time() < end:
                time.sleep(0.1)
                tree = get_tree(pid)
                if tree and button(tree, "Cancel"):
                    out["started"] = True
                    break
            end = time.time() + 15
            while out["started"] and time.time() < end:
                time.sleep(0.15)
                tree = get_tree(pid)
                if not tree:
                    continue
                if success:
                    if (button(tree, "Open") and button(tree, "Remove") and
                            not button(tree, "Cancel") and not button(tree, "Install")):
                        break
                    continue
                back = button(tree, "Install")
                if back and not button(tree, "Cancel"):
                    out["returned"] = True
                    time.sleep(0.3)
                    tree = get_tree(pid)
                    break
        nodes = showing(tree) if tree else []
        texts = [n.name for n in nodes if n.name]
        out["forbidden"] = [t for t in texts
                            if "Not Available" in t or "Cannot Be Installed" in t or "no such package" in t]
        if success:
            out["open"] = bool(tree and button(tree, "Open"))
            out["remove"] = bool(tree and button(tree, "Remove"))
            out["cancel"] = bool(tree and button(tree, "Cancel"))
            out["file_warning"] = any("Only install files you trust" in t for t in texts)
            out["spinner"] = any(n.role in ("progress bar", "spinner") for n in nodes)
            out["alive"] = app_pid() == pid
            out["ok"] = bool(out["install"] and out["started"] and out["open"] and out["remove"] and
                             not out["cancel"] and not out["file_warning"] and not out["spinner"] and
                             out["alive"] and not out["forbidden"])
        else:
            out["ok"] = bool(out["install"] and out["started"] and out["returned"] and not out["forbidden"])
        Path(result).write_text(json.dumps(out))
        return 0 if out["ok"] else 2
    finally:
        try:
            os.kill(pid, 15)
        except OSError:
            pass


def run_case(build, app, *, success):
    label = "success" if success else "failure"
    with tempfile.TemporaryDirectory(prefix=f"andesite-software-{label}.") as temp:
        temp = Path(temp)
        bindir, result = temp / "bin", temp / "result"
        bindir.mkdir()
        quarry = bindir / "quarry"
        if success:
            # foot is an installed mock package with a desktop app, so the page
            # after installation offers both Open and Remove.
            quarry.write_text(
                "#!/bin/sh\nprintf 'name = foot\\nversion = 1.26.0\\nsize = 18\\n"
                "summary = Fast Wayland terminal\\n'\n")
        else:
            quarry.write_text(
                "#!/bin/sh\nprintf 'name = harbortest\\nversion = 1.0-1\\nsize = 18\\nsummary = test\\n'\n")
        quarry.chmod(0o755)
        qpk = temp / ("foot-1.26.0-1.x86_64.qpk" if success else "harbortest-1.0-1.x86_64.qpk")
        qpk.write_bytes(b"test fixture\n")
        env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", MOCK_LIVE="1",
                   NO_AT_BRIDGE="0", SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        if success:
            env["EXPECT_SUCCESS"] = "1"
            env.pop("MOCK_FAIL", None)
        else:
            env["MOCK_FAIL"] = "1"
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app), str(qpk)],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=60)
        try:
            outcome = json.loads(result.read_text())
        except (OSError, ValueError):
            print(f"{label}: driver did not finish\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return False
        if not outcome["ok"]:
            print(f"{label}: failed: {outcome}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return False
    return True


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "--driver":
        return driver(sys.argv[2])
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    build = Path(sys.argv[1]).resolve()
    app = build / "software/andesite-software"
    if not app.is_file():
        print(f"no {app}; build src/shell first", file=sys.stderr)
        return 2
    for success in (False, True):
        if not run_case(build, app, success=success):
            return 1
    print("software file installation tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
