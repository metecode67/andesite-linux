"""Private, replaceable package trees. No root, maintainer scripts or tar extractall."""
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import re
import shutil
import tarfile
import tempfile


def relative(name):
    path = Path(name)
    if path.is_absolute() or ".." in path.parts or not path.parts:
        raise ValueError(f"Unsafe package path {name!r}")
    return path


def target(root, path, directory=False):
    parent = root
    for part in (path.parts if directory else path.parts[:-1]):
        parent /= part
        if parent.is_symlink():
            raise ValueError(f"Link in package path {parent}")
        if not parent.exists():
            parent.mkdir()
        if not parent.is_dir():
            raise ValueError(f"File in package path {parent}")
    dest = root / path
    if not directory and os.path.lexists(dest):
        raise ValueError(f"Package file conflict at {path}")
    return dest


def link_target(path, name):
    # Rebase absolute links and check each relative step, including dangling links.
    parts = [] if name.startswith("/") else list(path.parent.parts)
    for part in name.split("/"):
        if part == "..":
            if not parts:
                raise ValueError(f"Link escapes package tree at {path}")
            parts.pop()
        elif part not in ("", "."):
            parts.append(part)
    return os.path.relpath(Path(*parts), path.parent)


def unpack(stream, root):
    paths = []
    with tarfile.open(fileobj=stream, mode="r|*") as archive:
        for entry in archive:
            if entry.isdir() and Path(entry.name) == Path("."):
                continue
            path = relative(entry.name)
            dest = target(root, path, entry.isdir())
            if entry.isdir():
                continue
            if entry.isfile():
                with archive.extractfile(entry) as src, dest.open("xb") as out:
                    shutil.copyfileobj(src, out)
                dest.chmod(0o755 if entry.mode & 0o111 else 0o644)
            elif entry.issym():
                dest.symlink_to(link_target(path, entry.linkname))
            elif entry.islnk():
                source = root / relative(entry.linkname)
                if (source.resolve() != source or not source.is_file()
                        or not source.is_relative_to(root)):
                    raise ValueError(f"Invalid hard link at {path}")
                os.link(source, dest)
            else:
                raise ValueError(f"Unsupported package member {path}")
            paths.append(str(path))
    return paths


@contextmanager
def locked(parent):
    parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    fd = os.open(parent, os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        os.close(fd)


class Store:
    def __init__(self, path):
        self.path = path.absolute()
        self.current = self.path / "current"
        self.marker = self.path / ".andesite-cross"
        self.pending = self.path / ".next"

    def read(self):
        if not self.current.is_symlink():
            if self.current.exists():
                raise ValueError("Unknown active tree")
            return {}
        name = os.readlink(self.current)
        if not re.fullmatch(r"gen-[a-z0-9_]+", name) or (self.path / name).is_symlink():
            raise ValueError("Unknown active tree")
        return json.loads((self.current / "state.json").read_text())

    def _collect(self):
        active = os.readlink(self.current) if self.current.is_symlink() else None
        for child in self.path.iterdir():
            if (child.name != active and re.fullmatch(r"gen-[a-z0-9_]+", child.name)
                    and not child.is_symlink() and child.is_dir()):
                shutil.rmtree(child)

    def _open(self):
        if self.path.is_symlink() or self.marker.is_symlink() or not self.marker.is_file():
            raise ValueError(f"Unmanaged directory {self.path}")
        state = self.read()
        self._collect()
        if self.pending.is_symlink():
            self.pending.unlink()
        return state

    def _remove_empty(self):
        if all(child == self.marker for child in self.path.iterdir()):
            self.marker.unlink()
            self.path.rmdir()

    def recover(self, reconcile):
        """Finish an interrupted transaction under the writer lock, without a download."""
        if not self.path.exists():
            return {}
        with locked(self.path.parent):
            if not self.path.exists():
                return {}
            state = self._open()
            reconcile(state)
            if not state:
                self._remove_empty()
            return state

    def change(self, assemble, publish=None):
        """Assemble off-path. A single rename commits both files and ownership."""
        with locked(self.path.parent):
            if not self.path.exists():
                self.path.mkdir(mode=0o700)
                self.marker.touch(exist_ok=False)
            old = self._open()
            stage = Path(tempfile.mkdtemp(prefix="gen-", dir=self.path))
            root = stage / "files"
            root.mkdir()
            try:
                state = assemble(root, old)
                if state:
                    (stage / "state.json").write_text(json.dumps(state))
                    self.pending.symlink_to(stage.name)
                    self.pending.replace(self.current)
                else:
                    self.current.unlink(missing_ok=True)
                if publish:
                    publish(self.current / "files", old, state)
            finally:
                self._collect()
            if not state:
                self._remove_empty()
            return state
