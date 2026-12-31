"""The on-demand Other Distributions window, launched by Andesite Software."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import tempfile
import threading
import time

import debian
import ubuntu
from deb import Catalogue
from exports import Exports
from launch import store_for
from packages import change

ARCHIVES = {"debian": debian, "ubuntu": ubuntu}


class Backend:
    """Create, use and close the temporary SQLite index on the worker thread."""

    def __init__(self):
        self.work = None
        self.catalogue = None
        self.selected = None
        self.until = 0
        self.cancelled = threading.Event()

    def close(self):
        if self.catalogue:
            self.catalogue.db.close()
            self.catalogue = None
        if self.work:
            self.work.cleanup()
            self.work = None

    def index(self, distro, refresh=False):
        if refresh or distro != self.selected or not self.catalogue or time.monotonic() >= self.until:
            self.close()
            self.work = tempfile.TemporaryDirectory(prefix="andesite-software-")
            self.catalogue = Catalogue(Path(self.work.name), ARCHIVES[distro], self.cancelled.is_set)
            self.selected = distro
            self.until = time.monotonic() + 600
        return self.catalogue

    def request(self, distro, action, text):
        store = store_for(distro)
        exports = Exports(distro)
        if action == "search":
            return self.index(distro).search(text), store.recover(exports.reconcile)
        if action == "installed":
            state = store.recover(exports.reconcile)
        else:
            index = None if action == "remove" else self.index(distro, action == "update")
            state = change(store, action, text, index, exports)
        rows = [{"Package": name, "Version": state["packages"][name]["Version"]}
                for name in sorted(state.get("requests", {}))]
        return rows, state


def show(enable=False):
    import gi
    gi.require_version("Gtk", "3.0")
    from gi.repository import GLib, Gtk, Pango

    backend = Backend()
    worker = ThreadPoolExecutor(1)
    window = Gtk.Window(title="Other Distributions — Software")
    window.set_default_size(700, 520)
    window.set_icon_name("org.andesite.Software")
    box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12, margin=16)
    window.add(box)
    controls = Gtk.Box(spacing=8)
    source = Gtk.ComboBoxText()
    for key, adapter in ARCHIVES.items():
        source.append(key, f"{adapter.ORIGIN} {adapter.SOURCES[0][2]} · main")
    source.set_active(0)
    search = Gtk.SearchEntry(placeholder_text="Package name")
    installed = Gtk.Button(label="Installed")
    controls.pack_start(source, False, False, 0)
    controls.pack_start(search, True, True, 0)
    find = Gtk.Button(label="Search")
    controls.pack_start(find, False, False, 0)
    controls.pack_start(installed, False, False, 0)
    box.pack_start(controls, False, False, 0)
    note = Gtk.Label(label="Foreign apps can read and change your files. "
                     "Install and Update refresh shared dependencies for this distribution.",
                     wrap=True, xalign=0)
    box.pack_start(note, False, False, 0)
    scroll = Gtk.ScrolledWindow()
    scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    results = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
    scroll.add(results)
    box.pack_start(scroll, True, True, 0)
    status = Gtk.Label(xalign=0, wrap=True, selectable=True)
    box.pack_start(status, False, False, 0)
    busy = False
    closed = False

    def button(row, name, action):
        widget = Gtk.Button(label=action.title(), valign=Gtk.Align.CENTER)
        widget.connect("clicked", lambda _: submit(action, name))
        row.pack_start(widget, False, False, 0)

    def render(distro, rows, state):
        for child in results.get_children():
            child.destroy()
        for item in rows:
            name = item["Package"]
            row = Gtk.Box(spacing=8, margin=8)
            caption = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            caption.pack_start(Gtk.Label(label=f"{name}   {item['Version']}", xalign=0), False, False, 0)
            description = item.get("Description", "")
            if name == "libc6":
                description = "Runtime for downloaded programs and AppImages"
            detail = Gtk.Label(label=f"{ARCHIVES[distro].ORIGIN}  ·  {description}", xalign=0)
            detail.set_ellipsize(Pango.EllipsizeMode.END)
            caption.pack_start(detail, False, False, 0)
            row.pack_start(caption, True, True, 0)
            if name in state.get("requests", {}):
                button(row, name, "update")
                button(row, name, "remove")
            else:
                button(row, name, "install")
            results.add(row)
        results.show_all()

    def completed(future, distro, action, text):
        nonlocal busy
        busy = False
        if closed:
            return False
        controls.set_sensitive(True)
        results.set_sensitive(True)
        try:
            rows, state = future.result()
        except Exception as error:
            status.set_text(f"Could not complete {action}. {str(error)[:400]}")
            return False
        render(distro, rows, state)
        if action == "search":
            status.set_text("Showing up to 40 matches." if rows else "No packages found in main.")
        elif action == "installed":
            status.set_text("Search by package name." if rows else "No packages installed. Search by name.")
        else:
            status.set_text(f"{text} removed." if action == "remove" else
                            f"{text} ready. Look in Start or run andesite-cross run {distro} COMMAND.")
        return False

    def submit(action, text=""):
        nonlocal busy
        if busy:
            return
        distro = source.get_active_id()
        if action == "search":
            text = search.get_text().strip()
            if not text:
                action = "installed"
        busy = True
        controls.set_sensitive(False)
        results.set_sensitive(False)
        status.set_text({"installed": "Reading installed packages…", "remove": "Removing…",
                         "search": "Checking the signed catalogue…"}.get(action, "Verifying and installing…"))
        future = worker.submit(backend.request, distro, action, text)
        future.add_done_callback(lambda f: GLib.idle_add(completed, f, distro, action, text))

    def close(*args):
        nonlocal closed
        closed = True
        backend.cancelled.set()
        worker.submit(backend.close)
        worker.shutdown(wait=False)
        Gtk.main_quit()

    source.connect("changed", lambda _: submit("installed"))
    installed.connect("clicked", lambda _: submit("installed"))
    find.connect("clicked", lambda _: submit("search"))
    search.connect("activate", lambda _: submit("search"))
    window.connect("destroy", close)
    window.show_all()
    if enable:
        submit("install", "libc6")
    else:
        submit("installed")
    Gtk.main()
