"""Export only selected command names and a safe subset of desktop entries."""
from configparser import ConfigParser, Error
import json
import os
from pathlib import Path
import re
import shlex

from launch import ARCH, LOADER, data_home, store_for

TOKEN = r"[A-Za-z0-9_+][A-Za-z0-9._+-]*"
RUN = "/usr/bin/andesite-cross"


def wrapper(root, current, distro, program):
    """Resolve simple terminal commands once at installation, without executing them."""
    binary = root / "usr/bin" / program
    fallback = f'#!/bin/sh\nexec {RUN} run {distro} {program} "$@"\n'
    if not binary.is_file():
        return fallback
    with binary.open("rb") as file:
        header = file.read(65536)
    if (not header.startswith(b"\x7fELF") or b"/lib64/ld-linux-x86-64.so.2\0" not in header
            or any(lib in header for lib in (b"libX", b"libxcb", b"libQt", b"libgtk", b"libgdk",
                                             b"libwayland", b"libSDL", b"libvlc", b"libGL"))):
        return fallback
    # Keep session values dynamic. Quote the prefix, never interpolate package arguments.
    return f"""#!/bin/sh
usr={shlex.quote(str(current / 'files/usr'))}
lib="$usr/lib/{ARCH}"
export ANDESITE_CROSS={distro}
export PATH="$PATH:$usr/bin"
export XDG_DATA_DIRS="${{XDG_DATA_DIRS:-/usr/local/share:/usr/share}}:$usr/share"
export SSL_CERT_FILE="${{SSL_CERT_FILE:-/etc/ssl/certs/ca-certificates.crt}}"
if [ -d "$usr/lib/git-core" ]; then
    export GIT_EXEC_PATH="$usr/lib/git-core" GIT_TEMPLATE_DIR="$usr/share/git-core/templates"
    export GIT_SSL_CAINFO="${{GIT_SSL_CAINFO:-$SSL_CERT_FILE}}"
fi
exec "$lib/{LOADER}" --inhibit-cache --library-path "$lib:$lib/pulseaudio:$usr/lib" --argv0 {program} "$usr/bin/{program}" "$@"
"""


def entry(path):
    config = ConfigParser(interpolation=None, strict=False)
    if path.stat().st_size > 512 * 1024:
        return
    try:
        config.read(path, encoding="utf-8")
        data = config["Desktop Entry"]
        if data.get("Type") != "Application" or any(
                data.getboolean(k, False) for k in ("NoDisplay", "Hidden")):
            return
        command, *flags = shlex.split(data["Exec"])
        if command.startswith("/usr/bin/"):
            command = command[len("/usr/bin/"):]
        if not re.fullmatch(TOKEN, command) or any(
                not re.fullmatch(r"--?[A-Za-z0-9._=-]+|%[fFuU]", arg) for arg in flags):
            return
        name = " ".join(data["Name"].split()).replace("\\", "\\\\")
        return command, flags, name, data.get("Icon", ""), data.getboolean("Terminal", False)
    except (Error, KeyError, ValueError, UnicodeError):
        return


class Exports:
    def __init__(self, distro):
        self.distro = distro
        self.store = store_for(distro)
        self.places = {"bin": Path.home() / ".local/bin",
                       "applications": data_home() / "applications"}
        self.journal = self.store.path / ".exports"
        self.pending = self.journal.with_suffix(".pending")

    def locations(self, name):
        kind, leaf = name.split("/", 1)
        if not re.fullmatch(TOKEN, leaf):
            raise ValueError("Invalid export")
        return self.places[kind] / leaf, self.store.current / "exports" / name

    def prepare(self, root, old, state):
        folder = root.parent / "exports"
        names = set()
        for kind in self.places:
            (folder / kind).mkdir(parents=True)
        requests = state.get("requests", {})
        selected = {p for group in requests.values() for p in group}
        for p in sorted(selected):
            for item in state["packages"][p]["files"]:
                if not item.startswith(("usr/bin/", "usr/share/applications/")):
                    continue
                path = Path(item)
                # A metapackage can put its namesake command in a dependency
                # (libreoffice-common, vlc-bin). Keep unrelated helpers private.
                if path.parent == Path("usr/bin") and (p in requests or p in requests.get(path.name, ())):
                    if re.fullmatch(TOKEN, path.name) and os.access(root / item, os.X_OK):
                        leaf = f"bin/{self.distro}-{path.name}"
                        script = folder / leaf
                        script.write_text(wrapper(root, self.store.current, self.distro, path.name))
                        script.chmod(0o755)
                        names.add(leaf)
                if path.parent != Path("usr/share/applications") or path.suffix != ".desktop":
                    continue
                if not re.fullmatch(TOKEN, path.stem) or not (root / path).is_file():
                    continue
                details = entry(root / path)
                if not details:
                    continue
                program, flags, title, icon, terminal = details
                if not os.access(root / "usr/bin" / program, os.X_OK):
                    continue
                if not re.fullmatch(TOKEN, icon):
                    icon = "application-x-executable"
                for size in ("scalable", "128x128", "64x64", "48x48", "32x32"):
                    suffix = "svg" if size == "scalable" else "png"
                    rel = Path(f"usr/share/icons/hicolor/{size}/apps/{icon}.{suffix}")
                    if (root / rel).is_file():
                        icon = str(self.store.current / "files" / rel).replace("\\", "\\\\")
                        break
                leaf = f"applications/org.andesite.Cross.{self.distro}.{path.name}"
                args = " ".join([RUN, "run", self.distro, program, *flags])
                (folder / leaf).write_text(
                    f"[Desktop Entry]\nType=Application\nName={title} ({self.distro.title()})\n"
                    f"Exec={args}\nIcon={icon}\nTerminal={str(terminal).lower()}\n")
                names.add(leaf)
        for name in names:
            path, expected = self.locations(name)
            if os.path.lexists(path) and not (path.is_symlink() and path.readlink() == expected):
                raise ValueError(f"An existing file owns {path}")
            path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        if state:
            state["exports"] = sorted(names)
        # If interrupted during publication, clean stale owned links on the next operation.
        before = set(old.get("exports", []))
        if self.journal.exists():
            before.update(json.loads(self.journal.read_text()))
        self.pending.unlink(missing_ok=True)
        with self.pending.open("x") as file:
            json.dump(sorted(before | names), file)
        self.pending.replace(self.journal)

    def reconcile(self, state):
        self.pending.unlink(missing_ok=True)
        if self.journal.exists():
            self._publish(state, recovering=True)

    def publish(self, root, old, state):
        self._publish(state, recovering=False)

    def _publish(self, state, recovering):
        wanted = set(state.get("exports", []))
        for name in json.loads(self.journal.read_text()):
            path, expected = self.locations(name)
            if path.is_symlink() and path.readlink() == expected:
                if name not in wanted:
                    path.unlink()
            elif name in wanted:
                # Leave a file the user created after the interruption alone.
                if recovering:
                    if os.path.lexists(path):
                        continue
                    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
                path.symlink_to(expected)
        self.journal.unlink()
