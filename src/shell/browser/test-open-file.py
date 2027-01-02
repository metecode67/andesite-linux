#!/usr/bin/env python3
"""Opening a downloaded file must not block the browser's main loop.

Compiles a small LD_PRELOAD shim that delays stat() on files under one
directory, then drives the real browser through its exported org.gtk.Actions
interface while measuring main-loop D-Bus latency. Also checks that text files
open in the default application, executables and launch failures fall back to
Files (org.freedesktop.FileManager1.ShowItems), Show in folder falls back to
the directory handler when FileManager1 fails, a missing file falls back as
well, and that on_command_line() does not block the main loop either.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from gi.repository import Gio, GLib

SLOW_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static void delay(const char *path)
{
    const char *want = getenv("SLOW_STAT_PREFIX");
    size_t n = want ? strlen(want) : 0;
    if (!want || !path || strncmp(path, want, n) != 0) return;
    const char *ms = getenv("SLOW_STAT_MS");
    usleep((useconds_t)(ms ? atoi(ms) : 1500) * 1000);
}
int stat(const char *path, struct stat *buf)
{
    static int (*real)(const char *, struct stat *);
    if (!real) real = dlsym(RTLD_NEXT, "stat");
    delay(path);
    return real(path, buf);
}
int lstat(const char *path, struct stat *buf)
{
    static int (*real)(const char *, struct stat *);
    if (!real) real = dlsym(RTLD_NEXT, "lstat");
    delay(path);
    return real(path, buf);
}
int fstatat(int dirfd, const char *path, struct stat *buf, int flags)
{
    static int (*real)(int, const char *, struct stat *, int);
    if (!real) real = dlsym(RTLD_NEXT, "fstatat");
    delay(path);
    return real(dirfd, path, buf, flags);
}
int statx(int dirfd, const char *path, int flags, unsigned int mask, struct statx *buf)
{
    static int (*real)(int, const char *, int, unsigned int, struct statx *);
    if (!real) real = dlsym(RTLD_NEXT, "statx");
    delay(path);
    return real(dirfd, path, flags, mask, buf);
}
"""

FM_HELPER = r"""
import json, os, sys
import dbus, dbus.service, dbus.exceptions, dbus.mainloop.glib
from gi.repository import GLib
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
class FileManager(dbus.service.Object):
    def __init__(self):
        self.busname = dbus.service.BusName("org.freedesktop.FileManager1", bus)
        super().__init__(bus, "/org/freedesktop/FileManager1")
        self.log = os.environ["FM_LOG"]
    @dbus.service.method("org.freedesktop.FileManager1", in_signature="ass", out_signature="")
    def ShowItems(self, uris, startup_id):
        if any("show-fallback.txt" in uri for uri in uris):
            raise dbus.exceptions.DBusException("simulated FileManager1 failure",
                                                name="org.freedesktop.FileManager1.Failed")
        with open(self.log, "a") as f:
            f.write(json.dumps(["ShowItems", list(uris)]) + "\n")
    @dbus.service.method("org.freedesktop.FileManager1", in_signature="ass", out_signature="")
    def ShowFolders(self, uris, startup_id):
        with open(self.log, "a") as f:
            f.write(json.dumps(["ShowFolders", list(uris)]) + "\n")
FileManager()
GLib.MainLoop().run()
"""

DELAY_MS = 1500

# A blocking stat delays a reply by the full injected delay. Leave room for
# normal scheduling and WebKit startup jitter, but stay clearly below it.
BLOCK_LIMIT = DELAY_MS / 1000 * 0.75


def wait_for(pred, seconds, step=0.02):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(step)
    return False


def lines(path):
    try:
        return Path(path).read_text().splitlines()
    except FileNotFoundError:
        return []


def ping_loop(pings, stop):
    conn = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    while not stop.is_set():
        t = time.monotonic()
        try:
            conn.call_sync("org.andesite.Browser", "/org/andesite/Browser", "org.gtk.Actions", "List", None,
                           GLib.VariantType.new("(as)"), Gio.DBusCallFlags.NONE, 8000, None)
            pings.append((t, time.monotonic() - t, None))
        except Exception as e:
            pings.append((t, time.monotonic() - t, str(e)))
        stop.wait(0.12)


def activate(path, action="open-file"):
    quoted = str(path).replace("'", "\\'")
    return subprocess.Popen(
        ["gdbus", "call", "--session", "--dest", "org.andesite.Browser", "--object-path", "/org/andesite/Browser",
         "--method", "org.gtk.Actions.Activate", action, f"[<'{quoted}'>]", "{}"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def action_ready():
    return subprocess.run(
        ["gdbus", "call", "--session", "--dest", "org.andesite.Browser", "--object-path", "/org/andesite/Browser",
         "--method", "org.gtk.Actions.List"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5).returncode == 0


def fm_ready():
    return subprocess.run(
        ["gdbus", "call", "--session", "--dest", "org.freedesktop.DBus", "--object-path", "/org/freedesktop/DBus",
         "--method", "org.freedesktop.DBus.GetNameOwner", "org.freedesktop.FileManager1"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5).returncode == 0


def main(binary):
    browser = binary
    root = Path(tempfile.mkdtemp(prefix="andesite-browser-open."))
    procs = []
    try:
        for d in ("home", "config", "data/applications", "cache", "state/andesite", "runtime", "slow"):
            (root / d).mkdir(parents=True, exist_ok=True)
        (root / "runtime").chmod(0o700)
        shim = root / "slowstat.c"
        shim.write_text(SLOW_C)
        so = root / "slowstat.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-o", str(so), str(shim), "-ldl"], check=True)

        handler = root / "handler.sh"
        handler_log = root / "handler.log"
        handler.write_text(f"#!/bin/sh\nprintf '%s\\n' \"$1\" >> {handler_log}\n")
        handler.chmod(0o755)
        folder_handler = root / "folder-handler.sh"
        folder_log = root / "folder.log"
        folder_handler.write_text(f"#!/bin/sh\nprintf '%s\\n' \"$1\" >> {folder_log}\n")
        folder_handler.chmod(0o755)
        (root / "data/applications/org.example.TextHandler.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Text Handler\n"
            f"Exec={handler} %f\nMimeType=text/plain;\nNoDisplay=true\n")
        (root / "data/applications/org.example.FolderHandler.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Folder Handler\n"
            f"Exec={folder_handler} %f\nMimeType=inode/directory;\nNoDisplay=true\n")
        (root / "data/applications/org.example.BrokenHandler.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Broken Handler\n"
            "Exec=/nonexistent/andesite-missing-open-test %f\nMimeType=application/octet-stream;\nNoDisplay=true\n")
        (root / "config/mimeapps.list").write_text(
            "[Default Applications]\n"
            "text/plain=org.example.TextHandler.desktop;\n"
            "inode/directory=org.example.FolderHandler.desktop;\n"
            "application/octet-stream=org.example.BrokenHandler.desktop;\n")

        note = root / "slow/note.txt"
        note.write_text("a slow text file\n")
        cmd_note = root / "slow/cmdnote.txt"
        cmd_note.write_text("a slow command line file\n")
        fallback_dir = root / "slow/fallback"
        fallback_dir.mkdir()
        fallback_file = fallback_dir / "show-fallback.txt"
        fallback_file.write_text("shown through the folder handler\n")
        missing_open = root / "slow/missing-open.txt"
        exe = root / "program"
        shutil.copyfile("/bin/true", exe)
        exe.chmod(0o755)
        broken = root / "broken.blob"
        broken.write_bytes(b"\x00\x01\x02\x03\x04\x05")

        fm_log = root / "fm.log"
        fm_py = root / "fm.py"
        fm_py.write_text(FM_HELPER)
        fm = subprocess.Popen([sys.executable, str(fm_py)], env={**os.environ, "FM_LOG": str(fm_log)},
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        procs.append(fm)
        assert wait_for(fm_ready, 8), "fake FileManager1 service did not start"

        schema = os.environ.get("GSETTINGS_SCHEMA_DIR")
        assert schema, "GSETTINGS_SCHEMA_DIR must be set"
        env = {**os.environ,
               "HOME": str(root / "home"), "XDG_CONFIG_HOME": str(root / "config"),
               "XDG_DATA_HOME": str(root / "data"), "XDG_CACHE_HOME": str(root / "cache"),
               "XDG_STATE_HOME": str(root / "state"), "XDG_RUNTIME_DIR": str(root / "runtime"),
               "GSETTINGS_SCHEMA_DIR": schema, "GSETTINGS_BACKEND": "keyfile",
               "GDK_BACKEND": "x11", "GSK_RENDERER": "cairo", "WEBKIT_DISABLE_DMABUF_RENDERER": "1",
               "WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS": "1",
               "LD_PRELOAD": str(so), "SLOW_STAT_PREFIX": str(root / "slow") + "/",
               "SLOW_STAT_MS": str(DELAY_MS)}
        log = root / "browser.log"
        browser_log = open(log, "w")
        app = subprocess.Popen([browser], env=env, stdout=browser_log, stderr=subprocess.STDOUT)
        procs.append(app)
        try:
            assert wait_for(action_ready, 20), "browser did not expose actions: " + log.read_text()[-1000:]
            time.sleep(0.4)

            # app.open-file of a text file whose stat() takes DELAY_MS.
            pings, stop = [], threading.Event()
            mon = threading.Thread(target=ping_loop, args=(pings, stop), daemon=True)
            mon.start()
            time.sleep(0.2)
            t0 = time.monotonic()
            p = activate(note)
            p.wait(timeout=10)
            activate_s = time.monotonic() - t0
            got_handler = wait_for(lambda: any(str(note) in line for line in lines(handler_log)), 6)
            stop.set()
            mon.join(timeout=10)
            during = [d for ts, d, e in pings if ts >= t0 and e is None]
            ping_max = max(during) if during else None
            assert got_handler, f"default handler was not called for {note}"
            assert activate_s < BLOCK_LIMIT, f"app.open-file activation blocked for {activate_s:.3f}s"
            assert ping_max is not None and ping_max < BLOCK_LIMIT, f"main loop blocked for {ping_max}s during app.open-file"

            # Executable file: show in Files, never start it.
            before_handler = len(lines(handler_log))
            before_fm = len(lines(fm_log))
            p = activate(exe)
            p.wait(timeout=5)
            assert wait_for(lambda: any(str(exe.name) in line and "ShowItems" in line for line in lines(fm_log)[before_fm:]), 5), \
                f"executable did not fall back to Files: {lines(fm_log)[before_fm:]}"
            assert len(lines(handler_log)) == before_handler, "executable was passed to the default handler"

            # Launch failure: fall back to Files.
            before_fm = len(lines(fm_log))
            p = activate(broken)
            p.wait(timeout=5)
            assert wait_for(lambda: any(str(broken.name) in line and "ShowItems" in line for line in lines(fm_log)[before_fm:]), 5), \
                f"failed launch did not fall back to Files: {lines(fm_log)[before_fm:]}"

            # Show in folder: when FileManager1 rejects ShowItems, launch the
            # default directory handler with the parent folder URI, without
            # blocking the main loop on the slow directory lookup.
            before_folder = len(lines(folder_log))
            pings, stop = [], threading.Event()
            mon = threading.Thread(target=ping_loop, args=(pings, stop), daemon=True)
            mon.start()
            time.sleep(0.2)
            t0 = time.monotonic()
            p = activate(fallback_file, "show-file")
            p.wait(timeout=5)
            got_folder = wait_for(lambda: any(str(fallback_dir) in line for line in lines(folder_log)[before_folder:]), 6)
            assert got_folder, \
                f"FileManager1 failure did not launch the folder handler for {fallback_dir}: {lines(folder_log)[before_folder:]}"
            assert not any(str(fallback_file) in line for line in lines(folder_log)[before_folder:]), \
                "Show in folder passed the file instead of its parent folder"
            time.sleep(max(0.0, 0.5 - (time.monotonic() - t0)))
            stop.set()
            mon.join(timeout=10)
            during = [d for ts, d, e in pings if ts >= t0 and e is None]
            ping_max = max(during) if during else None
            assert ping_max is not None and ping_max < BLOCK_LIMIT, \
                f"main loop blocked for {ping_max}s during Show in folder fallback"

            # open-file for a path that no longer exists: the failed async GFile
            # query must fall back to ShowItems without blocking the main loop.
            before_fm = len(lines(fm_log))
            pings, stop = [], threading.Event()
            mon = threading.Thread(target=ping_loop, args=(pings, stop), daemon=True)
            mon.start()
            time.sleep(0.2)
            t0 = time.monotonic()
            p = activate(missing_open)
            p.wait(timeout=5)
            got_missing = wait_for(lambda: any(missing_open.name in line and "ShowItems" in line
                                               for line in lines(fm_log)[before_fm:]), 6)
            stop.set()
            mon.join(timeout=10)
            during = [d for ts, d, e in pings if ts >= t0 and e is None]
            ping_max = max(during) if during else None
            assert got_missing, \
                f"missing file did not fall back to Files: {lines(fm_log)[before_fm:]}"
            assert ping_max is not None and ping_max < BLOCK_LIMIT, \
                f"main loop blocked for {ping_max}s during missing-file open"

            # on_command_line(): existence check must not stall the main loop, and a
            # secondary invocation should return while the check is still pending.
            pings, stop = [], threading.Event()
            mon = threading.Thread(target=ping_loop, args=(pings, stop), daemon=True)
            mon.start()
            time.sleep(0.2)
            t0 = time.monotonic()
            second = subprocess.Popen([browser, str(cmd_note)], env=env,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            procs.append(second)
            second.wait(timeout=DELAY_MS / 1000 + 4)
            second_exit = time.monotonic() - t0
            time.sleep(max(0.0, 0.85 * DELAY_MS / 1000 - (time.monotonic() - t0)))
            stop.set()
            mon.join(timeout=10)
            during = [d for ts, d, e in pings if ts >= t0 and ts - t0 < 0.8 * DELAY_MS / 1000 and e is None]
            ping_max = max(during) if during else None
            assert second_exit < BLOCK_LIMIT, f"remote command line blocked for {second_exit:.3f}s"
            assert ping_max is not None and ping_max < BLOCK_LIMIT, f"main loop blocked for {ping_max}s during on_command_line"

            # A missing absolute path takes the address_from_input() fallback
            # after the async GFile query fails; that fallback must not block
            # the main loop on another stat of the slow path.
            pings, stop = [], threading.Event()
            mon = threading.Thread(target=ping_loop, args=(pings, stop), daemon=True)
            mon.start()
            time.sleep(0.2)
            t0 = time.monotonic()
            missing = root / "slow/missing.txt"
            second = subprocess.Popen([browser, str(missing)], env=env,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            procs.append(second)
            second.wait(timeout=DELAY_MS / 1000 + 4)
            second_exit = time.monotonic() - t0
            time.sleep(max(0.0, 1.2 * DELAY_MS / 1000 - (time.monotonic() - t0)))
            stop.set()
            mon.join(timeout=10)
            during = [d for ts, d, e in pings if ts >= t0 and ts - t0 < 1.15 * DELAY_MS / 1000 and e is None]
            ping_max = max(during) if during else None
            assert second_exit < BLOCK_LIMIT, f"missing path command line blocked for {second_exit:.3f}s"
            assert ping_max is not None and ping_max < BLOCK_LIMIT, \
                f"main loop blocked for {ping_max}s during missing path fallback"
            assert app.poll() is None, "browser exited during test"
        finally:
            browser_log.close()
    finally:
        for p in reversed(procs):
            if p.poll() is None:
                p.terminate()
        for p in reversed(procs):
            try:
                p.wait(timeout=5)
            except Exception:
                p.kill()
                p.wait()
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: test-open-file.py BROWSER")
    main(sys.argv[1])
