"""Reading an RPM package without the rpm program.

An RPM file is a fixed lead, a signature header, a main header, and a compressed cpio payload.
Everything here is read with bounds: sizes from the file are checked before memory is set aside,
the payload is walked entry by entry, and a damaged or hostile file raises ValueError. Scriptlets
in the header are ignored; only files in the payload are returned.

Entries yielded by Package.files() are provisional until the iterator finishes without an error:
the trailing cpio and compressor checks run at the end, so a caller must complete iteration before
committing any installed result. Of several names for one file, the first has the content and the
others come after it as hard links to that name. Special files are returned as what they are."""
from dataclasses import dataclass
import bz2
import gzip
import lzma
from pathlib import Path
import posixpath
import re
import stat
import struct
import subprocess
import zlib

LEAD_MAGIC = b"\xed\xab\xee\xdb"
HEADER_MAGIC = b"\x8e\xad\xe8\x01\x00\x00\x00\x00"
CPIO_MAGIC = (b"070701", b"070702")

MAX_HEADER = 32 << 20
MAX_INDEX = 200_000
MAX_NAME = 4096
MAX_FILE = 512 << 20
MAX_TOTAL = 8 << 30
MAX_FILES = 200_000
MAX_TRAILER = 1 << 20
MAX_VALUES = 2_000_000

RPMTAG_NAME = 1000
RPMTAG_VERSION = 1001
RPMTAG_RELEASE = 1002
RPMTAG_EPOCH = 1003
RPMTAG_REQUIRENAME = 1049
RPMTAG_PAYLOADFORMAT = 1124
RPMTAG_PAYLOADCOMPRESSOR = 1125

_HEX = re.compile(rb"[0-9a-fA-F]{8}")
_DECODE = "utf-8"


@dataclass(frozen=True)
class File:
    """One entry of the payload: path without a leading slash, permission bits, kind and bytes. Kinds are
    "f", "d", "l" and those of special files, and "h": another name for the file whose path is the content."""
    path: str
    mode: int
    kind: str
    content: bytes


@dataclass(frozen=True)
class Package:
    """The metadata of an RPM package; its files are read lazily by files()."""
    path: Path
    name: str
    version: str
    release: str
    epoch: int
    requires: tuple[str, ...]
    _payload: int
    _compressor: str

    def files(self):
        """Yields the payload entries one after another as File objects.

        Iterating to the end is part of reading: only then are the cpio trailer and the compressor
        checksum checked. Stop early and the entries already yielded are provisional."""
        with self.path.open("rb") as f:
            f.seek(self._payload)
            if self._compressor == "zstd":
                proc = subprocess.Popen(["zstd", "-dcq"], stdin=f, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
                try:
                    yield from self._entries(proc.stdout)
                    proc.stdout.close()
                    if proc.wait() != 0:
                        raise ValueError(f"{self.path}: damaged zstd payload")
                except GeneratorExit:
                    proc.kill()
                    proc.wait()
                    raise
                finally:
                    if proc.stdout is not None and not proc.stdout.closed:
                        proc.stdout.close()
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait()
                return
            stream = f
            if self._compressor == "gzip":
                stream = gzip.GzipFile(fileobj=f, mode="rb")
            elif self._compressor == "bzip2":
                stream = bz2.BZ2File(f, "rb")
            elif self._compressor in ("xz", "lzma"):
                stream = lzma.LZMAFile(f, "rb")
            try:
                yield from self._entries(stream)
            finally:
                if stream is not f:
                    stream.close()

    def _entries(self, stream):
        try:
            yield from self._cpio(stream)
            # Reading to the end also checks the checksum that the compressor put at the end.
            self._trailing(stream)
        except (OSError, EOFError, lzma.LZMAError, zlib.error):
            raise ValueError(f"{self.path}: damaged RPM payload") from None

    def _trailing(self, stream):
        extra = 0
        while True:
            block = stream.read(1 << 16)
            if not block:
                return
            if any(block):
                raise ValueError(f"{self.path}: data after the RPM payload")
            extra += len(block)
            if extra > MAX_TRAILER:
                raise ValueError(f"{self.path}: too much data after the RPM payload")

    def _cpio(self, stream):
        files, total, seen, linked = 0, 0, set(), {}
        while True:
            header = _read_exact(stream, 110, self.path, "cpio header")
            if header[:6] not in CPIO_MAGIC:
                raise ValueError(f"{self.path}: bad cpio header")
            if not all(_HEX.fullmatch(header[6 + i * 8:14 + i * 8]) for i in range(13)):
                raise ValueError(f"{self.path}: damaged cpio header")
            values = [int(header[6 + i * 8:14 + i * 8], 16) for i in range(13)]
            inode, mode, _, _, names, _, size, major, minor, _, _, namesize, checksum = values
            if not 1 <= namesize <= MAX_NAME:
                raise ValueError(f"{self.path}: bad cpio name size")
            raw = _read_exact(stream, namesize, self.path, "cpio name")
            if raw[-1] != 0 or b"\0" in raw[:-1]:
                raise ValueError(f"{self.path}: bad cpio name")
            name = _name(raw[:-1], self.path)
            _skip(stream, (-(110 + namesize)) % 4, self.path)
            if name == "TRAILER!!!":
                if size:
                    raise ValueError(f"{self.path}: damaged cpio trailer")
                if linked:
                    raise ValueError(f"{self.path}: a hard link has fewer names than it should")
                return
            if size > MAX_FILE or total + size > MAX_TOTAL:
                raise ValueError(f"{self.path}: file is too large")
            files += 1
            if files > MAX_FILES:
                raise ValueError(f"{self.path}: too many files")
            kind = _kind(mode, self.path)
            if name in seen:
                raise ValueError(f"{self.path}: duplicate path {name!r}")
            seen.add(name)
            content = _content(stream, size, self.path)
            if header[:6] == b"070702" and checksum != sum(content) & 0xffffffff:
                raise ValueError(f"{self.path}: cpio checksum mismatch")
            total += size
            _skip(stream, (-size) % 4, self.path)
            if kind != "f" or names < 2:
                yield File(name, mode & 0o7777, kind, content)
                continue
            # Only one of the names comes with the content, most often the last
            group = linked.setdefault((major, minor, inode), [names, mode, b"", []])
            if group[:2] != [names, mode] or content and group[2]:
                raise ValueError(f"{self.path}: damaged hard link {name!r}")
            group[2] = content or group[2]
            group[3].append(name)
            if len(group[3]) == names:
                del linked[major, minor, inode]
                first, *others = group[3]
                yield File(first, mode & 0o7777, "f", group[2])
                for other in others:
                    yield File(other, mode & 0o7777, "h", first.encode())


def _read_exact(stream, size, path, what):
    out = bytearray()
    while len(out) < size:
        block = stream.read(min(size - len(out), 1 << 18))
        if not block:
            raise ValueError(f"{path}: truncated {what}")
        out += block
    return bytes(out)


def _content(stream, size, path):
    out = bytearray()
    while len(out) < size:
        block = stream.read(min(size - len(out), 1 << 18))
        if not block:
            raise ValueError(f"{path}: truncated cpio file")
        out += block
    return bytes(out)


def _skip(stream, size, path):
    if size:
        padding = _read_exact(stream, size, path, "cpio padding")
        if any(padding):
            raise ValueError(f"{path}: damaged cpio padding")


def _name(raw, path):
    try:
        name = raw.decode(_DECODE)
    except UnicodeDecodeError:
        raise ValueError(f"{path}: file name is not UTF-8") from None
    if not name or any(c in name for c in "\x00\r\n\t"):
        raise ValueError(f"{path}: bad file name")
    if name.startswith("./"):
        name = name[2:]
    elif name.startswith("/"):
        raise ValueError(f"{path}: absolute file name")
    if name.endswith("/"):
        name = name.rstrip("/")
    parts = name.split("/")
    if not name or any(part in ("", ".", "..") for part in parts):
        raise ValueError(f"{path}: unsafe file name {name!r}")
    return posixpath.normpath(name)


def _kind(mode, path):
    kind = {stat.S_IFREG: "f", stat.S_IFDIR: "d", stat.S_IFLNK: "l", stat.S_IFCHR: "c",
            stat.S_IFBLK: "b", stat.S_IFIFO: "p", stat.S_IFSOCK: "s"}.get(stat.S_IFMT(mode))
    if kind is None:
        raise ValueError(f"{path}: unknown file type")
    return kind


def _read_header(f, path, what):
    if _read_exact(f, 8, path, f"{what} header") != HEADER_MAGIC:
        raise ValueError(f"{path}: bad {what} header magic")
    count, datalen = struct.unpack(">II", _read_exact(f, 8, path, f"{what} header"))
    if count > MAX_INDEX or 16 + count * 16 + datalen > MAX_HEADER:
        raise ValueError(f"{path}: {what} header is too large")
    table = _read_exact(f, count * 16, path, f"{what} header")
    data = _read_exact(f, datalen, path, f"{what} header")
    entries = {}
    values = 0
    for i in range(count):
        tag, kind, offset, number = struct.unpack_from(">IIII", table, i * 16)
        if kind not in range(10):
            raise ValueError(f"{path}: unknown {what} tag type")
        values += number
        if values > MAX_VALUES:
            raise ValueError(f"{path}: too many values in {what} header")
        if kind in (0, 1, 2, 3, 4, 5, 7):
            width = {0: 0, 1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1}[kind]
            if number > MAX_INDEX or offset + width * number > datalen:
                raise ValueError(f"{path}: {what} tag outside its header")
        elif kind == 6:
            if number != 1 or offset >= datalen or data.find(b"\0", offset) < 0:
                raise ValueError(f"{path}: {what} string tag outside its header")
        else:
            if number > MAX_INDEX or offset > datalen:
                raise ValueError(f"{path}: {what} array tag outside its header")
            at = offset
            for _ in range(number):
                end = data.find(b"\0", at)
                if end < 0:
                    raise ValueError(f"{path}: {what} array tag outside its header")
                at = end + 1
        if tag in entries:
            raise ValueError(f"{path}: duplicate {what} tag")
        entries[tag] = kind, offset, number
    return entries, data


def _decode(raw, path, what):
    try:
        value = raw.decode(_DECODE)
    except UnicodeDecodeError:
        raise ValueError(f"{path}: {what} is not UTF-8") from None
    if not value or "\n" in value or "\r" in value:
        raise ValueError(f"{path}: bad {what}")
    return value


def _string(entries, data, tag, path, what, required=False):
    item = entries.get(tag)
    if item is None:
        if required:
            raise ValueError(f"{path}: missing {what}")
        return None
    kind, offset, _ = item
    if kind != 6:
        raise ValueError(f"{path}: {what} has the wrong type")
    return _decode(data[offset:data.find(b"\0", offset)], path, what)


def _strings(entries, data, tag, path, what):
    item = entries.get(tag)
    if item is None:
        return ()
    kind, offset, number = item
    if kind == 6:
        return (_decode(data[offset:data.find(b"\0", offset)], path, what),)
    if kind not in (8, 9):
        raise ValueError(f"{path}: {what} has the wrong type")
    out, at = [], offset
    for _ in range(number):
        end = data.find(b"\0", at)
        if end < 0:
            raise ValueError(f"{path}: {what} is damaged")
        out.append(_decode(data[at:end], path, what))
        at = end + 1
    return tuple(out)


def _epoch(entries, data, path):
    item = entries.get(RPMTAG_EPOCH)
    if item is None:
        return 0
    kind, offset, number = item
    if kind != 4 or number != 1 or offset + 4 > len(data):
        raise ValueError(f"{path}: bad epoch")
    value = struct.unpack_from(">I", data, offset)[0]
    if value > 0x7fffffff:
        raise ValueError(f"{path}: bad epoch")
    return value


def _compressor(first, declared, path):
    if first.startswith(b"\x1f\x8b"):
        kind = "gzip"
    elif first.startswith(b"\xfd7zXZ\x00"):
        kind = "xz"
    elif first.startswith(b"\x28\xb5\x2f\xfd"):
        kind = "zstd"
    elif first.startswith(b"BZh"):
        kind = "bzip2"
    elif first.startswith(CPIO_MAGIC):
        kind = "none"
    elif declared == "lzma":
        kind = "lzma"
    else:
        raise ValueError(f"{path}: unknown payload compression")
    if declared is not None:
        declared = declared.lower()
        counts = {"none": "none", "gzip": "gzip", "bzip2": "bzip2", "xz": "xz", "lzma": "lzma", "zstd": "zstd"}
        if declared not in counts or counts[declared] != kind:
            raise ValueError(f"{path}: payload compression does not match the header")
    return kind


def read(path):
    """Reads the headers of the RPM package at `path`. The payload is read by Package.files()."""
    path = Path(path)
    with path.open("rb") as f:
        lead = _read_exact(f, 96, path, "RPM lead")
        if lead[:4] != LEAD_MAGIC:
            raise ValueError(f"{path}: not an RPM package")
        if lead[4] not in (3, 4) or lead[78:80] != b"\0\x05":
            raise ValueError(f"{path}: unsupported RPM format")
        _read_header(f, path, "signature")
        padding = (-f.tell()) % 8
        if padding and any(_read_exact(f, padding, path, "signature padding")):
            raise ValueError(f"{path}: damaged signature padding")
        entries, data = _read_header(f, path, "main")
        name = _string(entries, data, RPMTAG_NAME, path, "name", required=True)
        version = _string(entries, data, RPMTAG_VERSION, path, "version", required=True)
        release = _string(entries, data, RPMTAG_RELEASE, path, "release", required=True)
        epoch = _epoch(entries, data, path)
        requires = _strings(entries, data, RPMTAG_REQUIRENAME, path, "requirements")
        form = _string(entries, data, RPMTAG_PAYLOADFORMAT, path, "payload format")
        if form is not None and form != "cpio":
            raise ValueError(f"{path}: unsupported payload format {form!r}")
        declared = _string(entries, data, RPMTAG_PAYLOADCOMPRESSOR, path, "payload compressor")
        offset = f.tell()
        first = _read_exact(f, 6, path, "RPM payload")
        compressor = _compressor(first, declared, path)
    full = f"{version}-{release}"
    if epoch:
        full = f"{epoch}:{full}"
    return Package(path, name, full, release, epoch, requires, offset, compressor)
