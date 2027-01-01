"""Keep the strip plan identical without rereading already scanned ELF files."""
import builtins
import io
import os
from pathlib import Path
import shlex
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock


TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


def elf(etype, *, interp=False, soname=None, needed=None, elf_class=2):
    """An inert little-endian ELF header with optional program/dynamic headers."""
    strings = bytearray(b"\x00")

    def offset(s):
        n = len(strings)
        strings.extend(s.encode() + b"\x00")
        return n

    tags = [(5, 0x1000 + 512)]  # DT_STRTAB
    if soname:
        tags.append((14, offset(soname)))
    if needed:
        tags.append((1, offset(needed)))
    tags.extend(((10, len(strings)), (0, 0)))
    dynamic = b"".join(struct.pack("<QQ", *t) for t in tags)
    ph = []
    if etype == 3:
        ph.append((1, 4, 0, 0x1000, 0, 1024, 1024, 4096))
        ph.append((2, 4, 256, 0x1100, 0, len(dynamic), len(dynamic), 8))
        if interp:
            ph.append((3, 4, 768, 0x1300, 0, 1, 1, 1))
    ident = b"\x7fELF" + bytes((elf_class, 1, 1)) + bytes(9)
    head = struct.pack("<16sHHIQQQIHHHHHH", ident, etype, 62, 1, 0, 64, 0,
                       0, 64, 56, len(ph), 0, 0, 0)
    data = head + b"".join(struct.pack("<IIQQQQQQ", *p) for p in ph)
    if ph:
        data = data.ljust(256, b"\x00") + dynamic
        data = (data.ljust(512, b"\x00") + strings).ljust(1024, b"\x00")
    return data


class StopBeforePack(Exception):
    pass


class StripPlan(unittest.TestCase):
    def test_finish_reuses_scan_without_changing_plan(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            main = root / "pkg/usr/bin"
            sub = root / "subpkg/demo-dev/usr/lib"
            for p in (main, sub, root / "meta"):
                p.mkdir(parents=True)
            samples = {
                "01-exec with 'quote'": elf(2),
                "02-pie": elf(3, interp=True),
                "03-lib.so.1": elf(3, soname="libdemo.so.1", needed="libdep.so.2"),
                "04-dynamic.so": elf(3),  # no PT_INTERP or DT_SONAME
                "05-interp-with-soname.so": elf(3, interp=True, soname="libinterp.so"),
                "06-rel.o": elf(1),
                "07-static.a": b"!<arch>\n",  # an empty archive is sufficient
                "08-other-class": elf(2, elf_class=1),
                "09-other-type": elf(4),
                "10-short": b"\x7fELF",
                "11-plain": b"plain text\n",
                "12-bad.a": b"not an archive",
                "13-elf.a": elf(2),  # .a must actually have archive magic
                "14-archive-without-extension": b"!<arch>\n",
                "15-unreadable": elf(2),
            }
            # An incomplete program-header table causes elf_info() to reject it.
            samples["16-malformed"] = elf(3)[:64]
            for name, data in samples.items():
                (main / name).write_bytes(data)
            os.link(main / "01-exec with 'quote'", main / "zz-hardlink")
            (main / "zz-symlink").symlink_to("02-pie")
            (main / "zz-missing").symlink_to("missing")
            (sub / "01-lib.o").write_bytes(elf(1))
            (sub / "02-lib.a").write_bytes(b"!<arch>\n")

            # Same private, already-finished output tree throughout scan and planning.
            before = {p: (p.lstat().st_mode, p.lstat().st_mtime_ns,
                          os.readlink(p) if p.is_symlink() else p.read_bytes())
                      for base in (main, sub) for p in base.iterdir()}

            # Exact production finish(), including tidy(), scan(), strip(),
            # and the later metadata accumulation. Stop at the first pack
            # before any archive, repository, chroot or real strip operation.
            b = a.Builder.__new__(a.Builder)
            b.w, b.srcdir = root, "."
            b.r = SimpleNamespace(name="demo", subpackages=["demo-dev"],
                                  is_meta=False, options=[])
            b.logf, b.verbose = io.StringIO(), False
            b.run = mock.Mock()
            b.pack = mock.Mock(side_effect=StopBeforePack)

            def read(path, *args, **kwargs):
                if path == main / "15-unreadable":
                    raise OSError("synthetic read failure")
                return builtins.open(path, *args, **kwargs)

            with mock.patch.object(a, "open", side_effect=read, create=True), \
                    mock.patch.object(a, "elf_info", wraps=a.elf_info) as parsed:
                with self.assertRaises(StopBeforePack):
                    b.finish()

            plan = {
                "--strip-all": [main / "01-exec with 'quote'", main / "02-pie"],
                "--strip-unneeded": [main / "03-lib.so.1", main / "04-dynamic.so",
                                     main / "05-interp-with-soname.so"],
                "--strip-debug": [main / "06-rel.o", main / "07-static.a",
                                  sub / "01-lib.o", sub / "02-lib.a"],
            }
            lines = []
            for mode, paths in plan.items():
                for path in paths:
                    f = shlex.quote("/build/" + path.relative_to(root).as_posix())
                    lines.append(f'strip -D -p {mode} {f} || echo "warning: strip failed on "{f}')
            self.assertEqual((root / "meta/strip.sh").read_text(), "\n".join(lines) + "\n")
            self.assertEqual(b.logf.getvalue(), "==> stripping 9 files\n")
            b.run.assert_called_once_with(["bash", "/build/meta/strip.sh"])
            b.pack.assert_called_once_with(
                "demo", root / "pkg",
                {"demo": {"provides": {"libdemo.so.1", "04-dynamic.so", "libinterp.so"},
                          "needs": {"libdep.so.2"}},
                 "demo-dev": {"provides": set(), "needs": set()}})
            after = {p: (p.lstat().st_mode, p.lstat().st_mtime_ns,
                         os.readlink(p) if p.is_symlink() else p.read_bytes())
                     for base in (main, sub) for p in base.iterdir()}
            self.assertEqual(before, after)

            # Every eligible non-.a, non-link path gets parsed once by scan,
            # including malformed/unreadable paths. Archives are recognized
            # independently by their magic; the strip plan must not reread them.
            expected = [main / n for n in sorted(samples) if not n.endswith(".a")]
            expected.append(sub / "01-lib.o")
            self.assertEqual(parsed.call_args_list, [mock.call(p) for p in expected])


if __name__ == "__main__":
    unittest.main()
