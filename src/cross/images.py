"""Open an explicitly approved type 2 AppImage without FUSE or its runtime."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from launch import ARCH, LOADER, command, directory, environment


def bind_entry(entry, loader):
    """Keep /proc/self/exe pointing to AppRun for launchers that read AppRun.env.

    Only the disposable extraction is writable here. Never change the input
    AppImage, the system loader or a file outside the extracted AppDir.
    """
    if not entry.with_name("AppRun.env").is_file():
        return False
    with entry.open("rb") as file:
        header = file.read(64)
        if (len(header) < 64 or header[:6] != b"\x7fELF\x02\x01"
                or header[18:20] != b"\x3e\x00"):
            return False
        start = struct.unpack_from("<Q", header, 32)[0]
        size, count = struct.unpack_from("<HH", header, 54)
        end = file.seek(0, os.SEEK_END)
        if size != 56 or not 0 < count <= 256 or start + size * count > end:
            raise ValueError("Invalid AppRun program headers")
        for i in range(count):
            position = start + i * size
            file.seek(position)
            if file.read(4) == b"\x03\0\0\0":  # PT_INTERP
                break
        else:
            return False
    path = os.fsencode(loader) + b"\0"
    entry.chmod(0o700)
    with entry.open("r+b") as file:
        file.seek(end)
        file.write(path)
        file.seek(position + 8)
        file.write(struct.pack("<Q", end))
        file.seek(position + 32)
        file.write(struct.pack("<QQ", len(path), len(path)))
    return True


def offset(file):
    h = file.read(64)
    if (len(h) != 64 or h[:6] != b"\x7fELF\x02\x01" or h[8:11] != b"AI\x02"
            or h[18:20] != b"\x3e\x00"):
        raise ValueError("Expected an x86-64 type 2 AppImage")
    section = struct.unpack_from("<Q", h, 40)[0]
    size, count = struct.unpack_from("<HH", h, 58)
    start = section + size * count
    if size != 64 or not count or start > file.seek(0, os.SEEK_END) - 96:
        raise ValueError("Invalid AppImage section table")
    file.seek(start)
    if file.read(4) != b"hsqs":
        raise ValueError("No SquashFS at the end of the AppImage runtime")
    return start


def run_image(path, arguments=()):
    if os.geteuid() == 0:
        raise PermissionError("Open as the desktop user")
    root = directory("debian") / "current/files"
    if not (root / "usr/lib" / ARCH / LOADER).is_file():
        raise ValueError("Install the Debian runtime in Software first")
    with tempfile.TemporaryDirectory(prefix="andesite-image-") as tmp:
        folder = Path(tmp) / "AppDir"
        with path.open("rb") as file:
            start = offset(file)
            fd = file.fileno()
            subprocess.run(["/usr/bin/unsquashfs", "-no-xattrs", "-no-progress",
                            "-processors", "2", "-offset", str(start), "-d", folder,
                            f"/proc/self/fd/{fd}"], pass_fds=(fd,), check=True,
                           stdout=subprocess.DEVNULL)
        entry = folder / "AppRun"
        if not entry.resolve().is_relative_to(folder):
            raise ValueError("AppRun points outside the image")
        env = environment(root, "debian", entry)
        env.update(APPDIR=str(folder), APPIMAGE=str(path), ARGV0=str(path), OWD=os.getcwd())
        args = command(root, entry, [str(entry), *arguments], appdir=folder)
        if bind_entry(entry, root / "usr/lib" / ARCH / LOADER):
            env["LD_LIBRARY_PATH"] = args[args.index("--library-path") + 1]
            args = [str(entry), *arguments]
        result = subprocess.run(args, env=env)
        if result.returncode:
            raise ValueError(f"AppRun exited with status {result.returncode}")


def prompt(path):
    import threading
    import gi
    gi.require_version("Gtk", "3.0")
    from gi.repository import GLib, Gtk

    dialog = Gtk.MessageDialog(message_type=Gtk.MessageType.WARNING, text="Run this AppImage?")
    dialog.format_secondary_text(
        f"{path.name}\n\nAppImages have no trusted catalogue. This program can read, "
        "change and send your files and use your desktop session. Only run it if you trust its source.")
    dialog.add_button("Cancel", Gtk.ResponseType.CANCEL)
    dialog.add_button("Run", Gtk.ResponseType.ACCEPT)
    dialog.set_default_response(Gtk.ResponseType.CANCEL)
    response = dialog.run()
    dialog.destroy()
    if response != Gtk.ResponseType.ACCEPT:
        return

    def done(error):
        if error:
            failure = Gtk.MessageDialog(message_type=Gtk.MessageType.ERROR,
                                        buttons=Gtk.ButtonsType.CLOSE, text="Cannot open AppImage")
            failure.format_secondary_text(error)
            failure.run()
            failure.destroy()
        Gtk.main_quit()
        return False

    def work():
        try:
            run_image(path)
        except Exception as error:
            GLib.idle_add(done, str(error))
        else:
            GLib.idle_add(done, None)

    threading.Thread(target=work).start()
    Gtk.main()
