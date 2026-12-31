#!/usr/bin/env python3
"""Run under src/shell/test-session. Drive the installed browser's command-line and window actions."""
import os
import subprocess
import sys
import tempfile
import threading
import time
import xml.etree.ElementTree as ET
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from gi.repository import Gio, GLib

NAME = 'org.andesite.Browser'
ROOT = '/org/andesite/Browser'


def wait_for(label, predicate, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = predicate()
        if value:
            return value
        time.sleep(.02)
    raise AssertionError('timed out: ' + label)


def test(binary, work):
    # A unique loopback image request proves that WebKit actually parsed that
    # local document, not merely that GTK accepted the command or set a URI.
    hits = {p: threading.Event() for p in ('visible', 'discarded', 'survivor')}

    class Probe(BaseHTTPRequestHandler):
        def do_GET(self):
            event = hits.get(self.path.lstrip('/'))
            if event:
                event.set()
            self.send_response(204)
            self.end_headers()

        def log_message(self, *unused):
            pass

    with ThreadingHTTPServer(('127.0.0.1', 0), Probe) as server:
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        docs = {p: work / (p + '.html') for p in hits}
        for name, doc in docs.items():
            doc.write_text(f'<!doctype html><title>{name}</title>'
                           f'<img src="http://127.0.0.1:{server.server_port}/{name}">')
        so = work / 'hold.so'
        subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC', '-o', so,
                        Path(__file__).with_name('hold-stat.c'), '-ldl'], check=True)
        env = dict(os.environ, LD_PRELOAD=str(so), ANDESITE_HOLD_OPEN=str(docs['visible']),
                   ANDESITE_HOLD_CLOSE=str(docs['discarded']), G_DEBUG='fatal-criticals',
                   WEBKIT_DISABLE_DMABUF_RENDERER='1', WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS='1')
        bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)

        def call(path, interface, method, args=None):
            return bus.call_sync(NAME, path, interface, method, args, None,
                                 Gio.DBusCallFlags.NONE, 1500, None).unpack()

        def windows():
            xml, = call(ROOT + '/window', 'org.freedesktop.DBus.Introspectable', 'Introspect')
            return {n.attrib['name'] for n in ET.fromstring(xml).findall('node')}

        def first_window():
            try:
                return windows()
            except GLib.Error:
                return None

        def marker(name, kind):
            return Path(str(docs[name]) + '.' + kind)

        log = work / 'browser.log'
        children = []
        with log.open('w') as out:
            def launch(*args):
                p = subprocess.Popen([binary, *map(str, args)], env=env, stdout=out, stderr=out)
                children.append(p)
                return p

            def submit_while_held(name, *opts):
                started = time.monotonic()
                secondary = launch(*opts, docs[name])
                wait_for('real metadata query for ' + name, marker(name, 'entered').exists)
                assert secondary.wait(timeout=2) == 0, name + ' command failed'
                # Main loop and secondary process have both responded while the
                # worker is still at the gate. No elapsed-time guess is needed.
                call(ROOT, 'org.gtk.Actions', 'List')
                assert not marker(name, 'returned').exists(), name + ' query was not held'
                print(f'{name}: command returned with lookup pending ({time.monotonic()-started:.3f}s)', flush=True)

            try:
                app = launch()
                original = wait_for('original window', first_window)
                assert len(original) == 1, original
                submit_while_held('visible')
                assert not hits['visible'].is_set()
                marker('visible', 'release').touch()
                wait_for('actual visible local document load', hits['visible'].is_set)
                assert windows() == original
                print('visible: WebKit loaded the requested local document', flush=True)

                def close_new_window():
                    new = windows() - original
                    assert len(new) == 1, new
                    target = ROOT + '/window/' + new.pop()
                    # The new one-tab window closes through the Ctrl+W action.
                    # The original window keeps the application alive.
                    call(target, 'org.gtk.Actions', 'Activate', GLib.Variant('(sava{sv})', ('close-tab', [], {})))
                    wait_for('target window closed', lambda: windows() == original)

                assert launch('--new-window').wait(timeout=3) == 0
                close_new_window()  # control: same close, with no query pending
                print('control: ordinary one-tab window closed', flush=True)
                submit_while_held('discarded', '--new-window')
                close_new_window()
                assert not marker('discarded', 'returned').exists(), 'query completed before close'
                assert not hits['discarded'].is_set()
                marker('discarded', 'release').touch()
                wait_for('filesystem lookup returned', marker('discarded', 'returned').exists)
                # A second real document load confirms WebKit and the main loop
                # progressed after the discarded lookup, in the original window.
                secondary = launch(docs['survivor'])
                assert secondary.wait(timeout=3) == 0

                def still_original():
                    assert app.poll() is None, f'browser exited: {app.returncode}'
                    assert windows() == original, 'a replacement window appeared'
                    assert not hits['discarded'].is_set(), 'closed window loaded its delayed document'
                    return hits['survivor'].is_set()

                wait_for('surviving window loaded its document', still_original)
                end = time.monotonic() + 1
                while time.monotonic() < end:
                    still_original()
                    time.sleep(.03)
                assert 'CRITICAL' not in log.read_text(), 'critical browser diagnostics'
                print('closed target: no discarded document, replacement window or critical diagnostics', flush=True)
            except BaseException:
                print(log.read_text()[-5000:], file=sys.stderr)
                raise
            finally:
                for name in ('visible', 'discarded'):
                    marker(name, 'release').touch()
                for p in reversed(children):
                    if p.poll() is None:
                        p.terminate()
                    try:
                        p.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        p.kill()
                        p.wait()
                server.shutdown()
                worker.join(timeout=2)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('usage: slow-open.py BROWSER')
    with tempfile.TemporaryDirectory(prefix='andesite-cli-window.') as tmp:
        test(sys.argv[1], Path(tmp))
