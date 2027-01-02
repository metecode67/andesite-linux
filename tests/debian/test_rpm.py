#!/usr/bin/env python3
"""Tests for the RPM reader, with small packages made here. No rpm program, root or network is needed."""
import bz2
import gzip
import lzma
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "src/debian"))
import rpm  # noqa: E402

LEAD_MAGIC = b"\xed\xab\xee\xdb"
HEADER_MAGIC = b"\x8e\xad\xe8\x01\x00\x00\x00\x00"


def lead(name="test"):
    return (
        LEAD_MAGIC + bytes([4, 0]) + struct.pack(">HH", 0, 1) + name.encode()[:65].ljust(66, b"\0")
        + struct.pack(">HH", 1, 5) + b"\0" * 16
    )


def header(tags=None, entries=None, data=None, magic=HEADER_MAGIC, count=None, datalen=None):
    """One RPM header. `tags` is {tag: (kind, value)}; or pass raw entries/data."""
    if entries is None:
        entries, raw = [], bytearray()
        for tag, (kind, value) in sorted((tags or {}).items()):
            offset, number = len(raw), 1
            if kind in (6,):
                raw += value.encode() + b"\0"
            elif kind in (8, 9):
                raw += b"".join(x.encode() + b"\0" for x in value)
                number = len(value)
            elif kind == 7:
                raw += value
                number = len(value)
            elif kind == 5:
                raw += struct.pack(">Q", value)
            elif kind == 4:
                raw += struct.pack(">I", value)
            elif kind == 3:
                raw += struct.pack(">H", value)
            elif kind == 2:
                raw += struct.pack(">B", value)
            else:
                raise AssertionError(kind)
            entries.append((tag, kind, offset, number))
        data = bytes(raw)
    out = magic + struct.pack(">II", len(entries) if count is None else count, len(data) if datalen is None else datalen)
    for entry in entries:
        out += struct.pack(">IIII", *entry)
    return out + data


def cpio(entries, magic=b"070701", crc=False):
    """A newc cpio archive. `entries` is [(path, mode, content), ...]."""
    out = bytearray()

    def one(name, mode, content, ino, checksum=0, names=1):
        raw = name if isinstance(name, bytes) else name.encode() + b"\0"
        header = magic + b"".join(f"{v:08x}".encode() for v in (
            ino, mode, 0, 0, names, 0, len(content), 0, 0, 0, 0, len(raw), checksum))
        out.extend(header + raw + b"\0" * ((-(110 + len(raw))) % 4))
        out.extend(content + b"\0" * ((-len(content)) % 4))

    for ino, (name, mode, content, *link) in enumerate(entries, 1):  # link: the number of the file, and of its names
        checksum = sum(content) & 0xffffffff if crc else 0
        one(name, mode, content, link[0] if link else ino, checksum, *link[1:])
    one(b"TRAILER!!!\0", 0, b"", 0)
    return bytes(out)


def compress(raw, kind):
    if kind == "none":
        return raw
    if kind == "gzip":
        return gzip.compress(raw)
    if kind == "bzip2":
        return bz2.compress(raw)
    if kind == "xz":
        return lzma.compress(raw, format=lzma.FORMAT_XZ)
    if kind == "lzma":
        return lzma.compress(raw, format=lzma.FORMAT_ALONE)
    if kind == "zstd":
        return subprocess.run(["zstd", "-q", "-c"], input=raw, stdout=subprocess.PIPE, check=True).stdout
    raise AssertionError(kind)


def field(raw, index, value):
    at = 6 + 8 * index
    return raw[:at] + f"{value:08x}".encode() + raw[at + 8:]


FILES = [
    ("./usr/bin/hello", stat.S_IFREG | 0o4755, b"\x7fELF hello"),
    ("./usr/share/hello", stat.S_IFDIR | 0o755, b""),
    ("./usr/bin/hi", stat.S_IFLNK | 0o777, b"hello"),
    ("./etc/hello.conf", stat.S_IFREG | 0o644, b"answer=42\n"),
]
REQUIRES = ["libc.so.6()(64bit)", "libc.so.6(GLIBC_2.34)(64bit)", "rtld(GNU_HASH)"]


def package(path, files=FILES, kind="gzip", extra=None, raw=None, lead_bytes=None, sig=None, main=None, payload=None):
    tags = {
        1000: (6, "hello"), 1001: (6, "1.0"), 1002: (6, "2.el9"),
        1049: (8, REQUIRES), 1124: (6, "cpio"), 1125: (6, kind),
    }
    tags.update(extra or {})
    head = header(tags) if main is None else main
    body = compress(cpio(files) if raw is None else raw, kind) if payload is None else payload
    signature = header({1000: (4, 50)}) if sig is None else sig
    blob = (lead_bytes if lead_bytes is not None else lead()) + signature
    blob += b"\0" * ((-len(blob)) % 8) + head + body
    path.write_bytes(blob)
    return path


class Reading(unittest.TestCase):
    def setUp(self):
        self.t = Path(tempfile.mkdtemp(prefix="rpm-test."))
        self.addCleanup(shutil.rmtree, self.t, True)

    def assert_bad(self, path):
        with self.assertRaises(ValueError):
            pkg = rpm.read(path)
            list(pkg.files())

    def test_metadata_requires_and_files(self):
        for kind in ("none", "gzip", "bzip2", "xz", "lzma"):
            with self.subTest(kind=kind):
                p = package(self.t / f"a-{kind}.rpm", kind=kind)
                pkg = rpm.read(p)
                self.assertEqual((pkg.name, pkg.version, pkg.release, pkg.epoch), ("hello", "1.0-2.el9", "2.el9", 0))
                self.assertEqual(pkg.requires, tuple(REQUIRES))
                got = list(pkg.files())
                self.assertEqual([(f.path, f.mode, f.kind, f.content) for f in got], [
                    ("usr/bin/hello", 0o4755, "f", b"\x7fELF hello"),
                    ("usr/share/hello", 0o755, "d", b""),
                    ("usr/bin/hi", 0o777, "l", b"hello"),
                    ("etc/hello.conf", 0o644, "f", b"answer=42\n"),
                ])
                # Reading again gives the same package.
                self.assertEqual(list(pkg.files()), got)

    @unittest.skipUnless(shutil.which("zstd"), "needs zstd")
    def test_hard_links(self):
        f = 0o100755
        files = [("./usr/bin/a", f, b"", 7, 3), ("./usr/bin/other", f, b"", 8, 1), ("./usr/bin/b", f, b"", 7, 3), ("./usr/bin/c", f, b"program", 7, 3)]
        got = [(x.path, x.kind, x.content) for x in rpm.read(package(self.t / "x.rpm", files)).files()]
        self.assertEqual(got, [("usr/bin/other", "f", b""), ("usr/bin/a", "f", b"program"), ("usr/bin/b", "h", b"usr/bin/a"), ("usr/bin/c", "h", b"usr/bin/a")])
        for bad in (files[:3], [files[0], files[2][:1] + (0o100644,) + files[2][2:], files[3]], [files[3], files[0], ("./usr/bin/d", f, b"another", 7, 3)]):
            self.assert_bad(package(self.t / "x.rpm", bad))

    def test_zstd_payload(self):
        pkg = rpm.read(package(self.t / "z.rpm", kind="zstd"))
        self.assertEqual(pkg.version, "1.0-2.el9")
        self.assertEqual([f.path for f in pkg.files()], [f[0][2:] for f in FILES])

    def test_epoch_and_no_requires(self):
        p = package(self.t / "e.rpm", extra={1003: (4, 2), 1049: (8, [])})
        pkg = rpm.read(p)
        self.assertEqual((pkg.version, pkg.release, pkg.epoch, pkg.requires), ("2:1.0-2.el9", "2.el9", 2, ()))
        entries = list(pkg.files())
        self.assertEqual(len(entries), 4)

    def test_scripts_are_left_out(self):
        marker = self.t / "ran"
        script = f"#!/bin/sh\ntouch {marker}\n".encode()
        extra = {tag: (6, script.decode()) for tag in (1023, 1024, 1025, 1026, 1079, 1151, 1152)}
        pkg = rpm.read(package(self.t / "s.rpm", extra=extra))
        files = list(pkg.files())
        self.assertFalse(marker.exists())
        self.assertFalse(any(b"touch" in f.content for f in files))
        self.assertEqual([f.path for f in files], ["usr/bin/hello", "usr/share/hello", "usr/bin/hi", "etc/hello.conf"])

    def test_single_requirement_string(self):
        pkg = rpm.read(package(self.t / "one.rpm", extra={1049: (6, "libc.so.6")}))
        self.assertEqual(pkg.requires, ("libc.so.6",))

    def test_trailing_zero_padding_is_allowed(self):
        p = self.t / "pad.rpm"
        raw = cpio(FILES) + b"\0" * 16
        pkg = rpm.read(package(p, raw=raw, kind="gzip"))
        self.assertEqual(len(list(pkg.files())), 4)

    @unittest.skipUnless(shutil.which("zstd"), "needs zstd")
    def test_short_read_stops_cleanly(self):
        pkg = rpm.read(package(self.t / "many.rpm", kind="zstd"))
        it = pkg.files()
        first = next(it)
        self.assertEqual(first.path, "usr/bin/hello")
        it.close()

    def test_damaged_header_and_lead(self):
        raw = cpio(FILES)
        bad = self.t / "bad.rpm"
        cases = {
            "empty": b"",
            "short lead": lead()[:40],
            "bad lead magic": b"nope" + lead()[4:],
            "bad version": lead()[:4] + b"\x09" + lead()[5:],
            "bad signature type": lead()[:78] + b"\0\x04" + lead()[80:],
            "truncated signature": lead() + header({1000: (4, 1)})[:20],
            "bad signature magic": lead() + b"xxxxxxxx" + header({1000: (4, 1)})[8:],
            "bad main magic": lead() + header() + b"xxxxxxxx" + header({1000: (6, "x")})[8:] + raw,
            "huge index": lead() + header() + header(magic=HEADER_MAGIC, entries=[], data=b"", count=rpm.MAX_INDEX + 1),
            "huge data": lead() + header() + header(magic=HEADER_MAGIC, entries=[], data=b"", datalen=rpm.MAX_HEADER),
            "bad type": lead() + header() + header(entries=[(1000, 10, 0, 1)], data=b"x"),
            "outside data": lead() + header() + header(entries=[(1000, 6, 50, 1)], data=b"x"),
            "string without nul": lead() + header() + header(entries=[(1000, 6, 0, 1)], data=b"abc"),
            "duplicate tag": lead() + header() + header(entries=[(1000, 6, 0, 1), (1000, 6, 2, 1)], data=b"a\0b\0"),
            "missing name": lead() + header() + header({1001: (6, "1")}) + raw,
            "wrong name type": lead() + header() + header({1000: (4, 1), 1001: (6, "1"), 1002: (6, "1")}) + raw,
            "bad utf8": lead() + header() + header(entries=[(1000, 6, 0, 1), (1001, 6, 2, 1), (1002, 6, 4, 1)],
                                                        data=b"\xff\0" + b"1\0" + b"1\0") + raw,
            "bad epoch": lead() + header() + header({1000: (6, "x"), 1001: (6, "1"), 1002: (6, "1"), 1003: (6, "2")}) + raw,
            "bad payload format": lead() + header() + header({1000: (6, "x"), 1001: (6, "1"), 1002: (6, "1"), 1124: (6, "drpm")}) + raw,
            "compressor mismatch": lead() + header() + header({1000: (6, "x"), 1001: (6, "1"), 1002: (6, "1"), 1125: (6, "xz")}) + raw,
            "unknown compression": lead() + header() + header({1000: (6, "x"), 1001: (6, "1"), 1002: (6, "1")}) + b"notcpio",
            "missing payload": lead() + header() + header({1000: (6, "x"), 1001: (6, "1"), 1002: (6, "1")}),
        }
        for name, blob in cases.items():
            with self.subTest(name=name):
                bad.write_bytes(blob)
                self.assert_bad(bad)

    def test_damaged_payload(self):
        raw = cpio(FILES)
        bad = self.t / "bad.rpm"
        cases = {}
        # Bad cpio magic and hex.
        cases["cpio magic"] = package(bad, raw=b"070700" + raw[6:], kind="none")
        cases["cpio hex"] = package(bad, raw=raw[:6] + b"zzzzzzzz" + raw[14:], kind="none")
        # Name and size bounds.
        cases["namesize zero"] = package(bad, raw=field(raw, 11, 0), kind="none")
        cases["name too long"] = package(bad, raw=field(raw, 11, rpm.MAX_NAME + 1), kind="none")
        # Paths.
        for value in ("./../etc/passwd", "./a//b", "./a\nb"):
            cases["path " + repr(value)] = package(bad, raw=cpio([(value, stat.S_IFREG | 0o644, b"x")]), kind="none")
        cases["absolute path"] = package(bad, raw=cpio([("/etc/passwd", stat.S_IFREG | 0o644, b"x")]), kind="none")
        cases["duplicate"] = package(bad, raw=cpio([("./a", stat.S_IFREG | 0o644, b"1"), ("./a", stat.S_IFREG | 0o644, b"2")]), kind="none")
        cases["unknown mode"] = package(bad, raw=cpio([("./a", 0o12345, b"x")]), kind="none")
        # Declared sizes are rejected before their content is read.
        cases["huge file"] = package(bad, raw=field(raw, 6, rpm.MAX_FILE + 1), kind="none")
        # Non-zero padding, truncation, trailing garbage and broken compression.
        name_end = 110 + len(b"./usr/bin/hello\0")
        cases["nonzero padding"] = package(bad, raw=raw[:name_end] + b"xx" + raw[name_end + 2:], kind="none")
        cases["truncated header"] = package(bad, raw=raw[:50], kind="none")
        cases["truncated content"] = package(bad, raw=raw[:200], kind="none")
        cases["missing trailer"] = package(bad, raw=raw[:raw.find(b"TRAILER!!!") - 110], kind="none")
        cases["trailing data"] = package(bad, raw=raw + b"junk", kind="none")
        cases["broken gzip"] = package(bad, raw=b"not a cpio", payload=gzip.compress(raw)[:10], kind="gzip")
        cases["bad crc"] = package(bad, raw=cpio([("./a", stat.S_IFREG | 0o644, b"abc")], magic=b"070702", crc=True).replace(b"abc", b"abd", 1),
                                  kind="none")
        for name, p in cases.items():
            with self.subTest(name=name):
                self.assert_bad(p)

    def test_limits(self):
        p = package(self.t / "limits.rpm", kind="none")
        with mock.patch.object(rpm, "MAX_FILE", 4):
            self.assert_bad(p)
        with mock.patch.object(rpm, "MAX_TOTAL", 10):
            self.assert_bad(p)
        with mock.patch.object(rpm, "MAX_FILES", 2):
            self.assert_bad(p)
        with mock.patch.object(rpm, "MAX_NAME", 4):
            self.assert_bad(p)
        with mock.patch.object(rpm, "MAX_VALUES", 2):
            self.assert_bad(p)

    def test_crc_format(self):
        raw = cpio(FILES, magic=b"070702", crc=True)
        pkg = rpm.read(package(self.t / "crc.rpm", raw=raw, kind="none", extra={}))
        self.assertEqual(len(list(pkg.files())), 4)


if __name__ == "__main__":
    unittest.main()
