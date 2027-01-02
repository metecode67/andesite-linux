"""Reads an Arch package (.pkg.tar.zst) without unpacking it to the disk.

The package is a Zstandard-compressed tar archive whose .PKGINFO file names the
package, its version and what it requires. Everything else is read from the
archive in order and handed to the caller: regular files with their bytes,
directories, symbolic links and hard links. Metadata files and the .INSTALL
script are left out, and nothing from the package is executed.

An Arch package is hostile input: compressed and expanded sizes are bounded,
every path and link target is checked, and a damaged or unexpected archive is
an error.
"""
from contextlib import contextmanager
from dataclasses import dataclass, field
import io
import os
from pathlib import Path
import stat
import subprocess
import tarfile

MAX_PACKAGE = 4 << 30      # compressed package
MAX_TOTAL = 8 << 30        # bytes after decompression, including headers
MAX_FILE = 512 << 20       # content of one regular file
MAX_META = 1 << 20         # .PKGINFO
MAX_PATH = 4096            # one path or link target, in bytes
MAX_ENTRIES = 1 << 20      # tar members, including metadata
MAX_READ = 1 << 20         # a single read from the decompressed stream

METADATA = frozenset((".PKGINFO", ".BUILDINFO", ".MTREE", ".INSTALL"))


class _Limited:
    """The decompressed stream, refusing to pass more than `limit` bytes."""

    def __init__(self, stream, limit, name):
        self.stream, self.limit, self.left, self.name = stream, limit, limit, name

    def read(self, size):
        if size is None or size < 0:
            raise ValueError(f"{self.name}: unbounded read")
        if size == 0:
            return b""
        data = self.stream.read(size)
        self.left -= len(data)
        if self.left < 0:
            raise ValueError(f"{self.name} expands to more than {self.limit} bytes")
        return data


class _Input:
    """Forward-only view of the decompressed tar for tarfile.

    tarfile only needs to move forward in a stream; seeking backwards and
    reads larger than MAX_READ are refused so a damaged archive cannot make
    it read an arbitrary amount at once.
    """

    mode = "rb"

    def __init__(self, stream, name):
        self.stream, self.name, self.pos = stream, name, 0

    def readable(self):
        return True

    def writable(self):
        return False

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def read(self, size=-1):
        if size is None or size < 0:
            raise ValueError(f"{self.name}: unbounded read")
        if size > MAX_READ:
            raise ValueError(f"{self.name}: tar header or block is too large")
        data = self.stream.read(size)
        self.pos += len(data)
        return data

    def seek(self, offset, whence=io.SEEK_SET):
        if whence == io.SEEK_CUR:
            offset += self.pos
        elif whence != io.SEEK_SET:
            raise ValueError(f"{self.name}: cannot seek from the end")
        if offset < self.pos:
            raise ValueError(f"{self.name}: cannot seek backwards")
        while self.pos < offset:
            data = self.read(min(offset - self.pos, 1 << 16))
            if not data:
                break
        return self.pos

    def readinto(self, buffer):
        data = self.read(len(buffer))
        buffer[:len(data)] = data
        return len(data)

    def close(self):
        pass


def _identity(st):
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns


class _Source:
    """A zstd process reading the package, and its bounded tar input."""

    def __init__(self, path, max_package, max_total, identity=None):
        self.name = str(path)
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
        try:
            st = os.fstat(fd)
            if not stat.S_ISREG(st.st_mode):
                raise ValueError(f"{self.name} is not a regular file")
            if st.st_size > max_package:
                raise ValueError(f"{self.name} is larger than {max_package} bytes")
            self.identity = _identity(st)
            if identity is not None and self.identity != identity:
                raise ValueError(f"{self.name} changed while it was being read")
            self.file = os.fdopen(fd, "rb")
            fd = None
            self.proc = subprocess.Popen(
                ["zstd", "-dcq"], stdin=self.file, stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL)
        except BaseException:
            if fd is not None:
                os.close(fd)
            if getattr(self, "file", None) is not None:
                self.file.close()
            raise
        self.limited = _Limited(self.proc.stdout, max_total, self.name)
        self.input = _Input(self.limited, self.name)
        self.done = False

    def open(self):
        return tarfile.TarFile(name=self.name, mode="r", fileobj=self.input)

    def finish(self):
        """Reads to the end so zstd can check the whole compressed stream."""
        if self.done:
            return
        self.done = True
        error = None
        try:
            while self.limited.read(1 << 16):
                pass
        except Exception as e:
            error = e
        try:
            self.proc.stdout.close()
        except OSError:
            pass
        if error is not None and self.proc.poll() is None:
            self.proc.terminate()
        code = self.proc.wait()
        self.file.close()
        if error is not None:
            raise error
        if code != 0:
            raise ValueError(f"{self.name} is damaged or not a Zstandard package")

    def abort(self):
        if self.done:
            return
        self.done = True
        try:
            self.proc.stdout.close()
        except OSError:
            pass
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait()
        self.file.close()


@dataclass(frozen=True)
class Package:
    """The metadata of a package; `files()` reads its members as a stream."""

    name: str
    version: str
    requires: tuple
    path: Path = field(repr=False, compare=False)
    _identity: tuple = field(repr=False, compare=False)
    _limits: tuple = field(repr=False, compare=False)

    def files(self):
        """Yields File records one after the other, in archive order."""
        return _files(self)

    def __iter__(self):
        return self.files()


@dataclass(frozen=True)
class File:
    """One member of a package.

    `kind` is "f", "d", "l" for a symbolic link or "h" for a hard link, as in rpm.py. `content` holds the
    bytes of a regular file, the target bytes of a symlink or hardlink, or b""
    for a directory. `mode` contains the permission and special bits.
    """

    path: str
    mode: int
    kind: str
    content: bytes


@contextmanager
def _errors(name):
    try:
        yield
    except (tarfile.TarError, EOFError, UnicodeError) as e:
        raise ValueError(f"{name} is a damaged Arch package: {e}") from None


def _member_path(name, is_dir, source):
    if not name or "\x00" in name:
        raise ValueError(f"{source}: a member has an empty or broken name")
    if name.startswith("/"):
        raise ValueError(f"{source}: absolute member path {name!r}")
    while name.startswith("./"):
        name = name[2:]
    if (name == "" or name == ".") and is_dir:
        return "."
    if is_dir and name.endswith("/"):
        name = name[:-1]
    if not name or name == "." or name.startswith("/") or name.endswith("/"):
        raise ValueError(f"{source}: unsafe member path {name!r}")
    if any(part in ("", ".", "..") for part in name.split("/")):
        raise ValueError(f"{source}: unsafe member path {name!r}")
    if any(ord(c) < 0x20 or ord(c) == 0x7f for c in name):
        raise ValueError(f"{source}: control character in member path {name!r}")
    try:
        encoded = name.encode("utf-8")
    except UnicodeEncodeError:
        raise ValueError(f"{source}: member path is not UTF-8") from None
    if len(encoded) > MAX_PATH:
        raise ValueError(f"{source}: member path is too long")
    return name


def _link_bytes(link, source):
    if not link or "\x00" in link:
        raise ValueError(f"{source}: a link has an empty or broken target")
    raw = link.encode("utf-8", "surrogateescape")
    if len(raw) > MAX_PATH:
        raise ValueError(f"{source}: link target is too long")
    return raw


def _value(text, source, key):
    limit = 1024 if key == "depend" else 255
    if not text or len(text) > limit or any(c.isspace() or ord(c) < 0x20 or ord(c) == 0x7f for c in text):
        raise ValueError(f"{source}: {key} has an invalid value")
    return text


def _parse_pkg_info(data, source, max_meta):
    if len(data) > max_meta:
        raise ValueError(f"{source}: .PKGINFO is larger than {max_meta} bytes")
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        raise ValueError(f"{source}: .PKGINFO is not UTF-8") from None
    if "\x00" in text:
        raise ValueError(f"{source}: .PKGINFO contains a NUL byte")
    fields, requires = {}, []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        key, sep, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if not sep or not key or key[0] not in "abcdefghijklmnopqrstuvwxyz" or \
                not all(c in "abcdefghijklmnopqrstuvwxyz0123456789_" for c in key):
            raise ValueError(f"{source}: .PKGINFO line {number} is malformed")
        if key in ("pkgname", "pkgver"):
            if key in fields:
                raise ValueError(f"{source}: .PKGINFO names {key} more than once")
            fields[key] = _value(value, source, key)
        elif key == "depend":
            requires.append(_value(value, source, key))
    if "pkgname" not in fields or "pkgver" not in fields:
        raise ValueError(f"{source}: .PKGINFO has no package name or version")
    return fields["pkgname"], fields["pkgver"], tuple(requires)


def _read_member(tar, m, name, limit, source):
    if m.size > limit:
        raise ValueError(f"{source}: {name} is larger than {limit} bytes")
    file = tar.extractfile(m)
    if file is None:
        raise ValueError(f"{source}: cannot read {name}")
    chunks, left = [], m.size
    while left:
        chunk = file.read(min(left, 1 << 16))
        if not chunk:
            raise ValueError(f"{source}: {name} is truncated")
        chunks.append(chunk)
        left -= len(chunk)
    return b"".join(chunks)


def _metadata(path, max_package, max_total, max_meta, max_entries):
    source = _Source(path, max_package, max_total)
    try:
        with _errors(source.name):
            tar = source.open()
            count = 0
            for m in tar:
                count += 1
                if count > max_entries:
                    raise ValueError(f"{source.name}: too many archive members")
                name = _member_path(m.name, m.isdir(), source.name)
                if name == ".":
                    continue
                if name != ".PKGINFO":
                    continue
                if not m.isreg():
                    raise ValueError(f"{source.name}: .PKGINFO is not a regular file")
                data = _read_member(tar, m, ".PKGINFO", max_meta, source.name)
                name, version, requires = _parse_pkg_info(data, source.name, max_meta)
                return name, version, requires, source.identity
        raise ValueError(f"{source.name}: .PKGINFO is missing")
    finally:
        source.abort()


def read(path, *, max_package=MAX_PACKAGE, max_total=MAX_TOTAL, max_file=MAX_FILE,
         max_meta=MAX_META, max_entries=MAX_ENTRIES):
    """Reads an Arch package's metadata. Its files are then read one by one with `files()`."""
    for label, value in (("max_package", max_package), ("max_total", max_total),
                         ("max_file", max_file), ("max_meta", max_meta),
                         ("max_entries", max_entries)):
        if not isinstance(value, int) or isinstance(value, bool) or value <= 0:
            raise ValueError(f"{label} must be a positive number")
    path = Path(os.fspath(path))
    name, version, requires, identity = _metadata(path, max_package, max_total, max_meta, max_entries)
    limits = (max_package, max_total, max_file, max_meta, max_entries)
    return Package(name, version, requires, path, identity, limits)


def _files(package):
    max_package, max_total, max_file, max_meta, max_entries = package._limits
    source = _Source(package.path, max_package, max_total, package._identity)
    tar = None
    try:
        with _errors(source.name):
            tar = source.open()
            seen, metadata = set(), {}
            count = 0
            for m in tar:
                count += 1
                if count > max_entries:
                    raise ValueError(f"{source.name}: too many archive members")
                name = _member_path(m.name, m.isdir(), source.name)
                if name == ".":
                    if m.isdir():
                        continue
                    raise ValueError(f"{source.name}: unsafe member path {m.name!r}")
                if name in METADATA:
                    if not m.isreg():
                        raise ValueError(f"{source.name}: {name} is not a regular file")
                    if name in metadata:
                        raise ValueError(f"{source.name}: {name} appears more than once")
                    if name == ".PKGINFO":
                        data = _read_member(tar, m, name, max_meta, source.name)
                        if _parse_pkg_info(data, source.name, max_meta) != (package.name, package.version, package.requires):
                            raise ValueError(f"{source.name} changed while it was being read")
                    metadata[name] = True
                    continue
                if name in seen:
                    raise ValueError(f"{source.name}: {name!r} appears more than once")
                seen.add(name)
                mode = m.mode & 0o7777
                if m.isdir():
                    kind, content = "d", b""
                elif m.isreg():
                    kind, content = "f", _read_member(tar, m, name, max_file, source.name)
                elif m.issym():
                    kind, content = "l", _link_bytes(m.linkname, source.name)
                elif m.islnk():
                    target = _member_path(m.linkname, False, source.name)
                    kind, content = "h", target.encode("utf-8")
                else:
                    raise ValueError(f"{source.name}: unsupported member type for {name!r}")
                yield File(name, mode, kind, content)
            if ".PKGINFO" not in metadata:
                raise ValueError(f"{source.name}: .PKGINFO is missing")
            source.finish()
            if _identity(os.stat(package.path)) != package._identity:
                raise ValueError(f"{source.name} changed while it was being read")
    finally:
        if tar is not None:
            try:
                tar.close()
            except Exception:
                pass
        source.abort()
