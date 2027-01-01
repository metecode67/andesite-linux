#!/usr/bin/env python3
"""Reload all (Ctrl+Shift+R) must reload every open tab, not just the front one.

usage: test-reload-all.py BROWSER
"""
import http.server
import os
import socketserver
import subprocess
import sys
import threading
import time

import gi
from gi.repository import Gio, GLib


def wait_for(pred, seconds, step=0.05):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(step)
    return False


def main(browser):
    seen = []
    lock = threading.Lock()

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path in ("/one", "/two"):
                with lock:
                    seen.append(self.path)
            body = f"<html><title>{self.path}</title><body>{self.path}</body></html>".encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass

    server = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ,
               GDK_BACKEND="x11", GSK_RENDERER="cairo",
               WEBKIT_DISABLE_DMABUF_RENDERER="1",
               WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS="1",
               LC_ALL="C.UTF-8")
    window = "/org/andesite/Browser/window/1"

    def call(path, method, *args):
        return subprocess.run(
            ["gdbus", "call", "--session", "--dest", "org.andesite.Browser",
             "--object-path", path, "--method", method, *args],
            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10).returncode

    def count(path):
        with lock:
            return seen.count(path)

    app = subprocess.Popen([browser, f"http://127.0.0.1:{port}/one", f"http://127.0.0.1:{port}/two"],
                           env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        assert wait_for(lambda: call("/org/andesite/Browser", "org.gtk.Actions.List") == 0, 15), \
            "browser did not expose its actions"
        # Both tabs were restored before mapping; selecting each loads it.
        call(window, "org.gtk.Actions.Activate", "tab", "[1]", "{}")
        assert wait_for(lambda: count("/one") >= 1, 10), "first tab did not load"
        call(window, "org.gtk.Actions.Activate", "tab", "[2]", "{}")
        assert wait_for(lambda: count("/two") >= 1, 10), "second tab did not load"
        time.sleep(0.3)
        before_one, before_two = count("/one"), count("/two")

        assert call(window, "org.gtk.Actions.Activate", "reload-all", "[]", "{}") == 0, \
            "reload-all action failed"
        assert wait_for(lambda: count("/one") > before_one, 8), \
            "Reload all did not reload the first tab"
        assert wait_for(lambda: count("/two") > before_two, 8), \
            "Reload all did not reload the second tab"
        print("ok")
        return 0
    finally:
        app.terminate()
        try:
            app.wait(3)
        except subprocess.TimeoutExpired:
            app.kill()
        server.shutdown()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1]))
