#!/usr/bin/env python3
"""Tests of src/debian without root and without the network: a small archive with its own key, served
from a directory, and packages that try what they should not. With QUARRY set to a quarry that was
built with -DQUARRY_TEST (tests/quarry/run.sh), its installation is tested as well."""
import contextlib
from datetime import datetime, timedelta, timezone
import functools
import gzip
import hashlib
import http.server
import io
import json
import lzma
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest

TOP = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOP / "src/debian"))
import archive  # noqa: E402
import convert  # noqa: E402
import distributions  # noqa: E402
import helper  # noqa: E402
import resolve  # noqa: E402
import tex  # noqa: E402
import versions  # noqa: E402

LOADER = b"\x7fELF loader /lib/x86_64-linux-gnu/\0/usr/lib/x86_64-linux-gnu/\0/lib/\0/usr/lib/\0 end"


def tar(files, compress=lambda b: b):
    """files: {path: bytes, or (type, link), or (bytes, mode)}"""
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as t:
        for name, what in files.items():
            m = tarfile.TarInfo(name if name.startswith(("/", ".")) else "./" + name)
            m.mode, data = 0o644, b""
            if isinstance(what, bytes):
                data = what
            elif isinstance(what[0], bytes) and isinstance(what[1], int):
                data, m.mode = what
            else:
                m.type, m.linkname = what
            m.size = len(data)
            t.addfile(m, io.BytesIO(data))
    return compress(raw.getvalue())


def deb(path, control, files, postinst=None, kind=".xz", raw_data=None):
    compress = {".xz": lzma.compress, ".gz": gzip.compress, "": lambda b: b,
                ".zst": lambda b: subprocess.run(["zstd", "-qc"], input=b, stdout=subprocess.PIPE, check=True).stdout}
    ctl = {"control": "".join(f"{k}: {v}\n" for k, v in control.items()).encode()}
    if postinst:
        ctl["postinst"] = postinst.encode(), 0o755
    out = b"!<arch>\n"
    for name, data in (("debian-binary", b"2.0\n"), ("control.tar.xz", tar(ctl, lzma.compress)),
                       ("data.tar" + kind, raw_data if raw_data is not None else tar(files, compress[kind]))):
        out += f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n".encode() + data + b"\n" * (len(data) % 2)
    path.write_bytes(out)
    return path


class Versions(unittest.TestCase):
    def test_order(self):
        rising = ["1.0~beta1", "1.0~rc1-1", "1.0-1~deb13u1", "1.0-1", "1.0-1+b1", "1.0-1+deb13u1", "1.0-2", "1.0-10", "1.0a-1", "1.0+dfsg-1",
                  "1.0.1-1", "1.1-1", "1.10-1", "1:0.1-1", "2:0.1-1"]
        for i, a in enumerate(rising):
            for j, b in enumerate(rising):
                got = versions.compare(a, b)
                self.assertEqual((got > 0) - (got < 0), (i > j) - (i < j), f"{a} and {b}")

    def test_dependencies(self):
        self.assertEqual(versions.dependencies("libc6 (>= 2.14), a:any | b (<< 1~), c:i386, d [amd64]"),
                         [[("libc6", ">=", "2.14")], [("a", None, None), ("b", "<<", "1~")], [("i386-c", None, None)], [("d", None, None)]])
        self.assertEqual(versions.dependencies("a:amd64, b:native, c:arm64 | d:i386 (= 2), e:arm64"),
                         [[("a:amd64", None, None)], [("b", None, None)], [("i386-d", "=", "2")], []])
        with self.assertRaises(ValueError):
            versions.dependencies("a; rm -rf /")

    def test_names_for_quarry(self):
        self.assertEqual(versions.for_quarry("2:4.9-2~deb13u1"), "4.9-2~deb13u1")
        self.assertEqual(versions.for_quarry("1.0"), "1.0-0")
        self.assertEqual(versions.for_quarry("1-2-3"), "1.2-3")


class Base(unittest.TestCase):
    def setUp(self):
        self.t = Path(tempfile.mkdtemp(prefix="quarry-debian."))
        self.addCleanup(shutil.rmtree, self.t, True)
        self.system = convert.System(str(self.t / "root"), python="python3.13", perl="perl5.40.1")
        (self.t / "root").mkdir()

    def make(self, files=None, rec=None, needs=(), **kw):
        """Converts one package. Returns ({path: line of the file list}, info, {path: contents})."""
        rec = dict(name="x", version="1:1.0-1", summary="An\x1b[31m x", homepage="", source="", origin="main", sha256="0" * 64) | (rec or {})
        d = deb(self.t / "x.deb", {"Package": "x"}, files or {}, **kw)
        u = convert.unpack(d, self.system, self.t)
        natives = convert.settle(u, rec, (), self.system)
        self.block = convert.write(u, rec, needs, natives, "debian", self.t)
        info = {}
        for line in self.block.splitlines():
            k, _, v = line.partition(" = ")
            info.setdefault(k, []).append(v)
        raw = subprocess.run(["zstd", "-dcq", str(self.t / info["file"][0])], stdout=subprocess.PIPE, check=True).stdout
        with tarfile.open(fileobj=io.BytesIO(raw)) as t:
            self.members = t.getnames()
            content = {m.name: t.extractfile(m).read() for m in t if m.isreg()}
        lines = {line.split("\t")[4]: line.split("\t") for line in content[".FILES"].decode().splitlines()}
        return lines, info, content


class Conversion(Base):
    def test_every_compression(self):
        for kind in ("", ".gz", ".xz", ".zst"):
            lines, _, content = self.make({"usr/bin/x": (b"program", 0o755)}, kind=kind)
            self.assertEqual(content["usr/bin/x"], b"program")
            self.assertEqual(lines["usr/bin/x"][:3], ["f", "0755", "7"])

    def test_places(self):
        lines, info, _ = self.make({
            "bin/a": (b"a", 0o755), "usr/sbin/b": (b"b", 0o755), "usr/games/c": (b"c", 0o755), "lib/x86_64-linux-gnu/libd.so.1": b"d",
            "usr/lib64/ld-linux-x86-64.so.2": (tarfile.SYMTYPE, "../lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"),
            "usr/lib/libe.so.1": b"e", "opt/app/run": (b"f", 0o755), "etc/x.conf": b"g", "usr/share/doc/x/copyright": b"h"})
        self.assertEqual({p for p, f in lines.items() if f[0] != "d"}, {
            "usr/bin/a", "usr/bin/b", "usr/bin/c", "usr/lib/x86_64-linux-gnu/libd.so.1", "usr/lib/ld-linux-x86-64.so.2",
            "usr/lib/x86_64-linux-gnu/libe.so.1", "opt/app/run", "etc/x.conf", "usr/share/doc/x/copyright"})
        self.assertEqual(info["conffile"], ["/etc/x.conf"])
        self.assertEqual(info["command"], ["a", "b", "c"])
        self.assertTrue(all(f[1] == "0755" for f in lines.values() if f[0] == "d"))

    def test_headers_of_both_c_libraries(self):
        """Andesite's own are for musl. A compiler of Debian's finds the ones for glibc first."""
        for path in ("usr/include/features.h", "usr/include/both.h"):
            self.system.native[path] = "musl"
        files = {"usr/include/features.h": b"glibc", "usr/include/other.h": b"o", "usr/include/both.h": b"above",
                 "usr/include/x86_64-linux-gnu/both.h": b"own"}
        _, _, content = self.make(files)
        self.assertEqual({p[12:]: c for p, c in content.items() if p.startswith("usr/include/")}, {
            "x86_64-linux-gnu/features.h": b"glibc", "other.h": b"o", "x86_64-linux-gnu/both.h": b"own"})
        # An update of the package finds its own file there, and another package's file stays
        for owner, want in (("debian-x", True), ("debian-other", False)):
            self.system.foreign = {"usr/include/x86_64-linux-gnu/features.h": owner}
            _, _, content = self.make({"usr/include/features.h": b"glibc 2"})
            self.assertEqual("usr/include/x86_64-linux-gnu/features.h" in content, want)
        self.system.foreign = {}
        _, _, content = self.make({"usr/include/features.h": b"glibc"}, dict(name="i386-y"))
        self.assertIn("usr/include/i386-linux-gnu/features.h", content)

    def test_rights_and_special_files(self):
        lines, _, _ = self.make({"usr/bin/su": (b"x", 0o4755), "usr/bin/wall": (b"x", 0o2755), "usr/share/x/open": (b"x", 0o666),
                                 "usr/share/x/dev": (tarfile.CHRTYPE, ""), "usr/share/x/pipe": (tarfile.FIFOTYPE, "")})
        self.assertEqual({p: f[1] for p, f in lines.items() if f[0] == "f"}, {"usr/bin/su": "0755", "usr/bin/wall": "0755", "usr/share/x/open": "0644"})
        self.assertNotIn("usr/share/x/dev", lines)
        self.assertNotIn("usr/share/x/pipe", lines)

    def test_unsafe_paths(self):
        for path in ("./../../etc/passwd", "/../etc/x", "./usr/share/a\tb", "./usr/share/a\nb"):
            with self.subTest(path), self.assertRaises(ValueError):
                self.make({path: b"x"})

    def test_closed_places_are_those_of_quarry(self):
        text = (TOP / "src/quarry/foreign.c").read_text()
        closed = re.findall(r'"([^"]+)"', text[text.index("closed[] = {"):text.index("};", text.index("closed[] = {"))])
        self.assertGreater(len(closed), 50)
        for place in closed:
            path = place + "x" if place.endswith("/") else place
            self.assertTrue(convert.DROP.match(path), path)
        for path in ("usr/lib/python3.14/site-packages/x.pth", "usr/lib/python314.zip"):
            self.assertTrue(convert.DROP.match(path), path)
        for path in ("usr/lib/python3/dist-packages/x.zip", "usr/lib/python3.13/os.py"):
            self.assertFalse(convert.DROP.match(path), path)
        for path in ("var/lib/x/y", "boot/x", "home/u/x", "root/x", "run/x", "usr/local/bin/x", "lib/systemd/system/x.service"):
            self.assertNotIn(path, self.make({path: b"x", "usr/share/x/y": b""})[0])

    def test_links_lead_to_no_closed_place(self):
        root = self.t / "root"
        (root / "usr/lib/ssl").mkdir(parents=True)
        (root / "usr/share/open").mkdir(parents=True)
        for link, to in (("usr/lib/ssl/certs", "../../../etc/ssl/certs"), ("usr/share/var", "../../var"), ("usr/share/way", "open")):
            target = (root / link).parent / to
            target.mkdir(parents=True, exist_ok=True)
            (root / link).symlink_to(to)
        lines = self.make({"usr/lib/ssl/certs/x.pem": b"", "usr/share/var/x": b"", "usr/share/way/x": b""})[0]
        self.assertEqual([p for p, f in lines.items() if f[0] == "f"], ["usr/share/way/x"])

    def test_andesites_own_files_win(self):
        self.system.native["usr/share/common/a"] = "other"
        self.system.commands["tool"] = "tools"
        self.system.foreign["usr/share/common/b"] = "debian-y"
        (self.t / "root/usr/share/common/c").mkdir(parents=True)
        (self.t / "root/usr/share/flat").write_text("")
        lines, info, _ = self.make({"usr/share/common/a": b"", "usr/share/common/b": b"", "usr/share/common/c": b"", "usr/share/flat/d": b"",
                                    "usr/bin/tool": (b"", 0o755), "usr/share/common/e": b""}, needs=[("libc6", "2.41-12")])
        self.assertEqual([p for p, f in lines.items() if f[0] == "f"], ["usr/share/common/e"])
        self.assertEqual(info["depend"], ["debian-libc6>=2.41-12", "tools"])

    def test_no_script_runs_or_is_kept(self):
        mark = self.t / "ran"
        lines, info, content = self.make({"usr/bin/x": b""}, postinst=f"#!/bin/sh\ntouch {mark}\n")
        self.assertFalse(mark.exists())
        self.assertNotIn(".INSTALL", self.members)
        self.assertEqual(self.members[:2], [".PKGINFO", ".FILES"])

    def test_links_from_the_install_script(self):
        lines, _, _ = self.make({"usr/lib/x86_64-linux-gnu/blas/libblas.so.3": b"", "usr/share/code/bin/code": (b"", 0o755)}, postinst="""
update-alternatives --install /usr/lib/x86_64-linux-gnu/libblas.so.3 libblas.so.3 \\
    /usr/lib/x86_64-linux-gnu/blas/libblas.so.3 10 --slave /usr/share/x/y y /usr/share/not/here
ln -sf /usr/share/code/bin/code /usr/bin/code
ln -s "$DIR/x" /usr/bin/y
ln -s $(which code) /usr/bin/z
ln -f -s /usr/share/code/bin/code /usr/bin/vscode
ln -s /usr/share/code/bin/code /etc/profile.d/x.sh
update-alternatives --install /usr/bin/$NAME x /usr/share/code/bin/code 5
""")
        links = {p: f[5] for p, f in lines.items() if f[0] == "l"}
        self.assertEqual(links, {"usr/lib/x86_64-linux-gnu/libblas.so.3": "/usr/lib/x86_64-linux-gnu/blas/libblas.so.3",
                                 "usr/bin/code": "/usr/share/code/bin/code", "usr/bin/vscode": "/usr/share/code/bin/code"})

    def test_variables_and_loops_in_the_install_script(self):
        lines, info, content = self.make({
            "usr/lib/jvm/j/bin/java": (b"", 0o755), "usr/lib/jvm/j/bin/keytool": (b"", 0o755), "usr/share/php8-xml/dom.ini": b"; priority=15\nextension=dom.so\n",
            "usr/share/php8-xml/xsl.ini": b"extension=xsl.so\n"}, postinst="""
basedir=/usr/lib/jvm/j
jre_tools='java keytool'
other="$(rm -rf /)"
for i in $jre_tools; do
    update-alternatives \\
        --install \\
        /usr/bin/$i $i $basedir/bin/$i $priority $slave1
done
for i in $other *; do ln -s $basedir/bin/java /usr/bin/other-$i; done
if true; then
    inidir=/etc/php/8.4/mods-available
    for name in dom xsl ../../../passwd; do
        inifile=${name}.ini
        ucf --three-way /usr/share/php8-xml/${inifile} "${inidir}/${inifile}"
    done
fi
""")
        links = {p: f[5] for p, f in lines.items() if f[0] == "l"}
        self.assertEqual(links, {"usr/bin/java": "/usr/lib/jvm/j/bin/java", "usr/bin/keytool": "/usr/lib/jvm/j/bin/keytool",
                                 "etc/php/8.4/cli/conf.d/15-dom.ini": "/etc/php/8.4/mods-available/dom.ini",
                                 "etc/php/8.4/cli/conf.d/20-xsl.ini": "/etc/php/8.4/mods-available/xsl.ini"})
        self.assertEqual(content["etc/php/8.4/mods-available/dom.ini"], b"; priority=15\nextension=dom.so\n")
        self.assertIn("/etc/php/8.4/mods-available/xsl.ini", info["conffile"])

    def test_compiler_has_its_own_linker(self):
        lines, _, _ = self.make({"usr/libexec/gcc/x86_64-linux-gnu/14/collect2": (b"", 0o755)})
        self.assertEqual({p.rpartition("/")[2]: f[5] for p, f in lines.items() if f[0] == "l"}, {
            "as": "/usr/bin/x86_64-linux-gnu-as", "ld": "/usr/bin/x86_64-linux-gnu-ld"})

    def test_electron(self):
        entry = b"[Desktop Entry]\nType=Application\nName=X\nExec=/opt/X/x %U\n[Desktop Action New]\nExec=/opt/X/x --new\n"
        path = "usr/share/applications/x.desktop"
        _, info, content = self.make({path: entry, "opt/X/x": (b"", 0o755), "opt/X/chrome_100_percent.pak": b"", "usr/share/z": b"z"})
        self.assertEqual(content[path], entry.replace(b"Exec=", b"Exec=andesite-electron "))
        self.assertEqual((content["usr/share/z"], len(info["app"])), (b"z", 1))
        self.assertEqual(self.make({path: entry, "opt/X/x": (b"", 0o755)})[2][path], entry)

    def test_first_lines(self):
        _, _, content = self.make({
            "usr/bin/a": (b"#!/usr/bin/python3\nx", 0o755), "usr/bin/b": (b"#! /usr/bin/env python3\n", 0o755), "usr/bin/c": (b"#!/usr/bin/python3 -I\n", 0o755),
            "usr/bin/d": (b"#!/usr/bin/perl -w\n", 0o755), "usr/bin/e": (b"#!/usr/bin/python3.12\n", 0o755), "usr/share/x/f": b"#!/usr/bin/python3\n"})
        self.assertEqual([content[f"usr/bin/{c}"] for c in "abcde"], [
            b"#!/usr/bin/python3.13\nx", b"#!/usr/bin/python3.13\n", b"#!/usr/bin/python3.13 -I\n", b"#!/usr/bin/perl5.40.1 -w\n", b"#!/usr/bin/python3.12\n"])
        self.assertEqual(content["usr/share/x/f"], b"#!/usr/bin/python3\n")

    def test_loader_stays_away_from_musl(self):
        path = "usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"
        _, _, content = self.make({path: (LOADER, 0o755)})
        self.assertEqual(len(content[path]), len(LOADER))
        self.assertNotIn(b"\0/lib/\0", content[path])
        self.assertIn(b"/usr/lib/x86_64-linux-gnu/\0", content[path])
        with self.assertRaises(ValueError):
            self.make({path: (b"\x7fELF something else", 0o755)})

    def test_hard_links(self):
        self.system.native["usr/bin/perl"] = "perl"
        _, _, content = self.make({"usr/bin/perl": (b"perl", 0o755), "usr/bin/perl5.40.1": (tarfile.LNKTYPE, "./usr/bin/perl")})
        self.assertEqual(content["usr/bin/perl5.40.1"], b"perl")
        with self.assertRaises(ValueError):
            self.make({"usr/bin/x": (tarfile.LNKTYPE, "./etc/shadow")})

    def test_data_in_var(self):
        """What a link leads to takes its place, because /var is not for packages from elsewhere."""
        lines, _, content = self.make({"var/lib/units/currency.units": b"rates", "var/lib/other/x": b"no", "var/log/y": b"no",
                                       "usr/share/units/currency.units": (tarfile.SYMTYPE, "../../../var/lib/units/currency.units"),
                                       "usr/share/units/gone": (tarfile.SYMTYPE, "/var/lib/units/gone")})
        self.assertEqual(content["usr/share/units/currency.units"], b"rates")
        self.assertEqual(lines["usr/share/units/gone"][0], "l")
        self.assertFalse([p for p in lines if p.startswith("var")])

    def test_usual_names(self):
        lines, info, _ = self.make({"usr/bin/wine-stable": (b"1", 0o755), "usr/bin/a-stable": (b"1", 0o755), "usr/bin/a": (b"2", 0o755)})
        self.assertEqual((lines["usr/bin/wine"][5], lines["usr/bin/a"][0]), ("wine-stable", "f"))
        self.assertEqual(info["command"], ["a", "a-stable", "wine", "wine-stable"])

    def test_wine_library(self):
        dll = bytes(range(200))
        _, _, content = self.make({"usr/i686-w64-mingw32/lib/zlib1.dll": dll, "usr/share/after": b"after"})
        made = content["usr/lib/i386-linux-gnu/wine/i386-windows/zlib1.dll"]
        self.assertEqual((made[:64], made[64:96], made[96:]), (dll[:64], b"Wine builtin DLL" + bytes(16), dll[96:]))
        self.assertEqual((content["usr/i686-w64-mingw32/lib/zlib1.dll"], content["usr/share/after"]), (dll, b"after"))

    def test_files_below_own_links(self):
        lines, _, _ = self.make({"usr/share/x/data": (tarfile.SYMTYPE, "../real"), "usr/share/x/data/file": b"1"})
        self.assertIn("usr/share/real/file", lines)
        with self.assertRaises(ValueError):
            self.make({"usr/share/a": (tarfile.SYMTYPE, "a"), "usr/share/a/b": b""})
        with self.assertRaises(ValueError):
            self.make({"usr/share/a": (tarfile.SYMTYPE, "../../../../x"), "usr/share/a/b": b"", "usr/share/a/../../../y": b""})

    def test_record(self):
        entry = b"[Desktop Entry]\nType=Application\nName=X\x07 app\nCategories=Graphics;\nIcon=x\n[Other]\nName=No\n"
        _, info, _ = self.make({"usr/share/applications/x.desktop": (entry, 0o755), "usr/share/applications/y.desktop": entry + b"", "usr/bin/x": b""},
                               rec=dict(source="src (1.0)"))
        self.assertEqual(info["version"], ["1.0-1"])
        self.assertEqual(info["debversion"], ["1:1.0-1"])
        self.assertEqual(info["base"], ["debian-src"])
        self.assertEqual(info["app"][0], "x.desktop\tX  app\t\tGraphics\tx")
        self.assertNotIn("\x1b", self.block)

    def test_damaged(self):
        for raw in (b"", b"not xz", lzma.compress(b"not tar" * 100)):
            with self.subTest(raw[:8]), self.assertRaises((ValueError, OSError, tarfile.TarError, EOFError, lzma.LZMAError)):
                self.make(raw_data=raw)
        (self.t / "x").write_bytes(b"!<arch>\n" + b"x" * 30)
        with self.assertRaises(ValueError), archive.member(self.t / "x", "data"):
            pass


class Archive(Base):
    """A distribution with a key of its own."""
    def setUp(self):
        super().setUp()
        self.home, self.www = self.t / "gnupg", self.t / "www"
        self.home.mkdir(0o700)
        self.key = self.new_key("archive")
        self.ring = self.t / "ring.gpg"
        self.ring.write_bytes(self.gpg("--export", self.key))
        self.packages = {}
        handler = functools.partial(type("Quiet", (http.server.SimpleHTTPRequestHandler,), {"log_message": lambda *a: None}), directory=str(self.www))
        self.www.mkdir()
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.base = f"http://127.0.0.1:{self.server.server_port}"
        self.dist = distributions.Distribution("Test 1", "Test", str(self.ring), ((self.base, "one", "one", 30), (self.base, "one-security", "one-security", 30)), ("main",))
        os.environ["no_proxy"] = "127.0.0.1"

    def gpg(self, *args, stdin=b""):
        return subprocess.run(["gpg", "--homedir", str(self.home), "--batch", "--yes", "-q", "--pinentry-mode", "loopback", "--passphrase", "", *map(str, args)],
                              input=stdin, stdout=subprocess.PIPE, check=True).stdout

    def new_key(self, name, expire="0"):
        self.gpg("--quick-generate-key", name, "ed25519", "sign", expire)
        return name

    def add(self, name, files=None, version="1.0-1", suite="one", **control):
        pool = self.www / "pool"
        pool.mkdir(exist_ok=True)
        fields = {"Package": name, "Version": version, "Architecture": "amd64"} | {k.replace("_", "-"): v for k, v in control.items()}
        path = deb(pool / f"{name}_{version.replace(':', '.')}{'_i386' * (fields['Architecture'] == 'i386')}.deb", fields, files if files is not None else {f"usr/bin/{name}": (name.encode(), 0o755)})
        data = path.read_bytes()
        self.packages.setdefault(suite, {})[name, fields["Architecture"]] = fields | {"Filename": f"pool/{path.name}", "Size": len(data), "SHA256": hashlib.sha256(data).hexdigest()}

    def publish(self, suite, key=None, when=None, tamper=lambda text: text, extra=(), **fields):
        files = dict(extra)
        for arch, others in (("amd64", ("amd64", "all")), ("i386", ("i386", "all"))):
            files.setdefault(f"main/binary-{arch}/Packages.xz", lzma.compress("\n".join(
                "".join(f"{k}: {v}\n" for k, v in p.items()) for p in self.packages.get(suite, {}).values() if p["Architecture"] in others).encode()))
        for path, data in files.items():
            (self.www / "dists" / suite / path).parent.mkdir(parents=True, exist_ok=True)
            (self.www / "dists" / suite / path).write_bytes(data)
        when = when or datetime.now(timezone.utc)
        head = {"Origin": "Test", "Suite": suite, "Codename": suite, "Date": when.strftime("%a, %d %b %Y %H:%M:%S UTC")} | fields
        text = "".join(f"{k}: {v}\n" for k, v in head.items()) + "SHA256:\n" + "".join(
            f" {hashlib.sha256(data).hexdigest()} {len(data)} {path}\n" for path, data in files.items())
        signed = self.gpg("-u", key or self.key, "--clearsign", stdin=text.encode())
        (self.www / "dists" / suite / "InRelease").write_bytes(tamper(signed))

    def publish_all(self):
        self.publish("one")
        self.publish("one-security")

    def refresh(self, i386=False):
        archive.refresh(self.t / "catalogue.db", "test", self.dist, i386=i386)
        return archive.Catalogue(self.t / "catalogue.db")

    def refused(self, why, **kw):
        self.publish("one-security")
        self.publish("one", **kw)
        with self.assertRaises(ValueError) as e:
            self.refresh()
        self.assertIn(why, str(e.exception))
        self.assertFalse((self.t / "catalogue.db").exists())


class Trust(Archive):
    def test_good(self):
        self.add("a", Description="An a")
        self.publish_all()
        self.assertEqual(self.refresh().get("a")["summary"], "An a")

    def test_who_signed(self):
        self.refused("signature", key=self.new_key("stranger"))
        self.refused("signature", tamper=lambda t: t.replace(b"Suite: one", b"Suite: two"))
        self.refused("signature", tamper=lambda t: re.search(rb"Origin.*Packages.xz\n", t, re.S)[0])

    def test_text_outside_the_signature_does_not_count(self):
        self.refused("too old", when=datetime.now(timezone.utc) - timedelta(days=40),
                     tamper=lambda t: f"Date: {datetime.now(timezone.utc):%a, %d %b %Y %H:%M:%S} UTC\n\n".encode() + t)

    def test_age_and_name(self):
        now = datetime.now(timezone.utc)
        self.refused("too old", when=now - timedelta(days=31))
        self.refused("too old", Valid_Until=None, **{"Valid-Until": (now - timedelta(hours=1)).strftime("%a, %d %b %Y %H:%M:%S UTC")})
        self.refused("future", when=now + timedelta(days=3))
        self.refused("not of Test one", Codename="two")
        self.refused("not of Test one", Origin="Other")

    def test_changed_index_and_package(self):
        self.add("a")
        self.publish_all()
        xz = self.www / "dists/one/main/binary-amd64/Packages.xz"
        good = xz.read_bytes()
        xz.write_bytes(good[:-1] + b"\0")
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.refresh()
        xz.write_bytes(good)
        a = self.refresh().get("a")
        pool = self.www / "pool/a_1.0-1.deb"
        pool.write_bytes(pool.read_bytes()[:-1] + b"\0")
        out = self.t / "a.deb"
        with self.assertRaisesRegex(ValueError, "checksum"):
            archive.download([(a["url"], out, a["size"], a["sha256"])])
        self.assertFalse(out.exists())

    def test_strange_addresses(self):
        for url in ('file:///etc/passwd', 'http://x/"\noutput = "/etc/x', "http://x/a b", "ftp://x/a"):
            with self.subTest(url), self.assertRaisesRegex(ValueError, "address"):
                archive.download([(url, self.t / "x", 1, "0" * 64)])

    def test_only_what_changed_is_read_again(self):
        self.add("a")
        self.add("b", suite="one-security")
        self.publish_all()
        self.refresh()
        self.packages["one-security"].clear()
        self.add("b", suite="one-security", version="1.1-1")
        self.publish("one-security")
        (self.www / "dists/one/main/binary-amd64/Packages.xz").unlink()
        cat = self.refresh()
        self.assertEqual((cat.get("a")["version"], cat.get("b")["version"]), ("1.0-1", "1.1-1"))
        self.assertEqual(cat.db.execute("SELECT count(*) FROM packages").fetchone()[0], 2)


PROGRAMS = """---
File: DEP-11
Version: '1.0'
Origin: test
---
Type: desktop-application
ID: org.test.Draw
Package: draw
Name:
  de: Malen
  C: 'Draw: it''s easy'
Summary:
  C: >-
    Draw pictures
    with a pen
  de: Bilder malen
Categories:
- Graphics
- 2DGraphics
Icon:
  cached:
  - name: draw_draw.png
    width: 48
    height: 48
  - name: draw_draw.png
    width: 64
    height: 64
Launchable:
  desktop-id:
  - org.test.Draw.desktop
---
Type: font
ID: org.test.Font
Package: fonts-test
Name:
  C: A Font
---
Type: desktop-application
ID: gone.desktop
Package: ../gone
Name:
  C: Gone
---
Type: desktop-application
ID: plain.desktop
Package: plain
Name:
  C: "Pl\\xE4in\\tone"
Icon:
  stock: plain
  cached:
  - name: ../../plain.png
    width: 64
    height: 64
"""


class Programs(Archive):
    def setUp(self):
        super().setUp()
        self.add("draw")
        self.add("plain")
        icons = io.BytesIO()
        with tarfile.open(fileobj=icons, mode="w:gz") as tar:
            for name in ("./draw_draw.png", "../../plain.png"):
                ti = tarfile.TarInfo(name)
                ti.size = 3
                tar.addfile(ti, io.BytesIO(b"png"))
        self.extra = {"main/dep11/Components-amd64.yml.xz": lzma.compress(PROGRAMS.encode()), "main/dep11/icons-64x64.tar.gz": icons.getvalue()}

    def test_list(self):
        self.publish("one", extra=self.extra)
        self.publish("one-security")
        rows = [tuple(r) for r in self.refresh().db.execute("SELECT package, id, name, summary, categories, icon FROM apps")]
        icon = self.t / "icons/one-main-programs/draw_draw.png"
        self.assertEqual(rows, [("draw", "org.test.Draw.desktop", "Draw: it's easy", "Draw pictures with a pen", "Graphics;2DGraphics", str(icon)),
                                ("plain", "", "Pläin one", "", "", "plain")])
        self.assertEqual(icon.read_bytes(), b"png")
        self.assertEqual([p.name for p in self.t.rglob("*.png")], ["draw_draw.png"])
        # programs that have gone from the list go from here
        self.publish("one")
        self.assertEqual(self.refresh().db.execute("SELECT count(*) FROM apps").fetchone()[0], 0)

    def test_changed_list(self):
        self.publish("one", extra=self.extra)
        self.publish("one-security")
        (self.www / "dists/one/main/dep11/Components-amd64.yml.xz").write_bytes(lzma.compress(b"---\n"))
        with self.assertRaises(ValueError):
            self.refresh()


class Tex(unittest.TestCase):
    def setUp(self):
        self.t = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.t)

    def file(self, path, text=""):
        (self.t / path).parent.mkdir(parents=True, exist_ok=True)
        (self.t / path).write_text(text)

    def test_index(self):
        for path in ("tree/tex/latex/base/article.cls", "tree/tex/latex/base/.hidden", "tree/ls-R", "tree/README"):
            self.file(path)
        self.assertEqual(tex.index(self.t / "tree").decode().split("\n", 1)[1],
                         "./:\nREADME\ntex\n\n./tex:\nlatex\n\n./tex/latex:\nbase\n\n./tex/latex/base:\narticle.cls\n\n")

    def test_lists(self):
        self.file("parts/fmtutil-cnf/texlive/b.cnf", "pdftex")
        self.file("parts/fmtutil-cnf/texlive/a.cnf", "latex")
        self.file("parts/fontmap-cfg/own.cfg", "Map own.map")
        self.file("web2c/fmtutil-hdr.cnf", "# head")
        self.assertEqual(tex.lists(self.t / "parts", self.t / "web2c"), {
            "fmtutil.cnf-TEXLIVEDIST": b"# head\nlatex\npdftex", "fmtutil.cnf-DEBIAN": b"",
            "updmap.cfg-TEXLIVEDIST": b"", "updmap.cfg-DEBIAN": b"Map own.map"})


class Results(unittest.TestCase):
    """What programs without rights leave for the helper, which reads it with rights."""
    def setUp(self):
        import pwd
        from unittest import mock
        self.t = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.t)
        self.work, self.secret = self.t / "work", self.t / "secret"
        (self.work / "made/deep/er").mkdir(parents=True)
        self.secret.mkdir()
        (self.secret / "key").write_text("secret")
        for patch in (mock.patch.object(helper, "WORK", self.work), mock.patch.object(helper, "USER", pwd.getpwuid(os.getuid()).pw_name)):
            patch.start()
            self.addCleanup(patch.stop)

    def test_ordinary(self):
        (self.work / "made/a").write_text("1")
        (self.work / "made/deep/er/b").write_text("2")
        self.assertEqual(list(helper.results("made")), [("a", b"1"), ("deep/er/b", b"2")])
        self.assertEqual(list(helper.results("made/deep")), [("er/b", b"2")])
        self.assertEqual(list(helper.results("absent/too")), [])

    def test_links_lead_nowhere(self):
        (self.work / "made/file").symlink_to(self.secret / "key")
        (self.work / "made/dir").symlink_to(self.secret)
        (self.work / "made/deep/er/dir").symlink_to(self.secret)
        os.link(self.secret / "key", self.work / "made/hard")
        os.mkfifo(self.work / "made/pipe")
        self.assertEqual(list(helper.results("made")), [])
        (self.work / "top").symlink_to(self.secret)
        (self.work / "middle").symlink_to(self.t)
        for top in ("top", "middle/secret", "made/deep/er/dir"):
            self.assertEqual(list(helper.results(top)), [], top)

    def test_names_and_size(self):
        (self.work / "made/a\n").write_text("a second line in the list of files that go later")
        (self.work / "made/.hidden").write_text("1")
        self.assertEqual(list(helper.results("made")), [])
        (self.work / "made/big").write_bytes(bytes(100))
        with self.assertRaisesRegex(OSError, "larger"):
            list(helper.results("made", 99))

    def test_links_take_nothing_elsewhere(self):
        """A package can have links where the helper writes with rights."""
        made, key = self.t / "made", self.secret / "key"
        made.mkdir()
        file = made / "loaders.cache"
        for link in (file, made / "loaders.cache.new"):
            link.symlink_to(key)
            self.assertTrue(helper.write(file, b"1"))
            self.assertEqual((file.is_symlink(), file.read_bytes(), key.read_text()), (False, b"1", "secret"))
            self.assertFalse((made / "loaders.cache.new").is_symlink())
            file.unlink()
        (made / "way").symlink_to(self.secret)
        with contextlib.redirect_stderr(io.StringIO()):
            for path in (made / "way/key", made / "way/new/er/key"):
                self.assertFalse(helper.write(path, b"1"))
                self.assertFalse(helper.reaches(path))
        self.assertEqual((key.read_text(), os.listdir(self.secret)), ("secret", ["key"]))
        self.assertTrue(helper.write(made / "new/er/key", b"1"))
        self.assertEqual((made / "new/er/key").stat().st_mode & 0o777, 0o644)

    def test_tex(self):
        """The programs run without rights, and a link that they leave in place of a directory gives nothing."""
        from unittest import mock
        have, var = self.t / "have", self.t / "var"
        have.mkdir()
        for made, want in (((lambda d: d.symlink_to(self.secret)), {}), ((lambda d: (d.mkdir(), (d / "latex.fmt").write_bytes(b"f"), (d / "a.log").write_bytes(b""))), {"latex.fmt": b"f"})):
            kept = {}

            def run(what, to):
                (self.work / to).mkdir(parents=True)
                if what == "formats":
                    made(self.work / to / "var")
                return True
            with mock.patch.multiple(tex, HAVE=have, VAR=var), mock.patch.object(tex.os, "access", return_value=True):
                tex.generate(lambda path, data: kept.update({str(path.relative_to(var)): data}), set(), run, helper.results)
            self.assertEqual({k: v for k, v in kept.items() if k not in ("ls-R", "state")}, want)
            self.assertIn("state", kept)
            shutil.rmtree(self.work / "tex")
        # When a program fails, what there was stays, and the next time tries again
        for name in ("latex.fmt", "tex.fmt", "state"):
            (var / name).parent.mkdir(exist_ok=True)
            (var / name).write_text("old")
        kept = {}
        with mock.patch.multiple(tex, HAVE=have, VAR=var), mock.patch.object(tex.os, "access", return_value=True):
            stay = tex.generate(lambda path, data: kept.update({path.name: data}), {str(var / n) for n in ("latex.fmt", "tex.fmt", "state", "gone")},
                                lambda what, to: run(what, to) and what != "formats", helper.results)
        self.assertEqual((set(kept), {p.name for p in stay}), ({"latex.fmt", "ls-R"}, {"latex.fmt", "tex.fmt"}))


class LocalProviders(unittest.TestCase):
    """Resolve explicit local .debs against a generated catalogue without downloads."""
    def setUp(self):
        import worker
        self.worker = worker
        self.temp = tempfile.TemporaryDirectory(prefix="quarry-local-provides.")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.catalogue = archive.Catalogue(self.root / "catalogue.db", readonly=False)
        self.addCleanup(self.catalogue.db.close)

    def add(self, name, version="1", **fields):
        r = {"Package": name, "Version": version, "Architecture": "amd64",
             "Filename": f"pool/{name}.deb", "Size": "1", "SHA256": "0" * 64} | fields
        self.catalogue.add(io.StringIO("".join(f"{k}: {v}\n" for k, v in r.items()) + "\n"),
                           "https://example.invalid", "test", "test")
        self.catalogue.finish()

    def local(self, name, version="1", **fields):
        r = {"Package": name, "Version": version, "Architecture": "amd64"} | fields
        return self.worker.local(deb(self.root / f"{name}.deb", r, {}))

    def choose(self, *local):
        files = {rec["name"]: rec for rec in local}
        return resolve.resolve(self.worker.With(self.catalogue, files), files, "Test")

    def test_explicit_local_provides(self):
        self.add("archive-helper", Provides="virtual-plain, virtual-api (= 2:1.0)")
        app = self.local("app", Depends="virtual-plain, virtual-api (>= 2:1.0~rc1)")
        helper = self.local("local-helper", "1", Architecture="all",
                            Provides="virtual-plain, virtual-api (= 2:1.0)")
        chosen, needs, native = self.choose(app, helper)
        self.assertEqual(set(chosen), {"app", "local-helper"})
        self.assertEqual(needs["app"], ["local-helper"])
        self.assertEqual(chosen["local-helper"]["origin"], "file")
        self.assertEqual(chosen["local-helper"]["sha256"], helper["sha256"])
        self.assertEqual(native, {})

    def test_only_local_provider_satisfies(self):
        app = self.local("app", **{"Pre-Depends": "virtual-api (= 2)"})
        helper = self.local("local-helper", Provides="virtual-api (= 2)")
        chosen, needs, _ = self.choose(app, helper)
        self.assertEqual(set(chosen), {"app", "local-helper"})
        self.assertEqual(needs["app"], ["local-helper"])

    def test_work_makes_concrete_dependencies_without_downloading(self):
        from unittest import mock
        app = self.local("app", Depends="virtual-api (>= 2)")
        helper = self.local("local-helper", "7", Provides="virtual-api (= 2)")
        root, out = self.root / "system", self.root / "out"
        root.mkdir()
        out.mkdir()
        work = self.worker.Work(root=root)
        with mock.patch.multiple(self.worker, DEBS=self.root / "debs", OUT=out), \
                mock.patch.object(self.worker, "download", side_effect=AssertionError("unexpected download")):
            files = {r["name"]: r for r in (app, helper)}
            blocks = work.make(self.catalogue, list(files), files)
            work.index(blocks)
        self.assertEqual(set(blocks), {"app", "local-helper"})
        app_info = self.worker.fields(blocks["app"])
        helper_info = self.worker.fields(blocks["local-helper"])
        self.assertEqual(app_info["depend"], ["debian-local-helper>=7-0"])
        self.assertEqual(helper_info["origin"], ["file"])
        self.assertEqual(helper_info["debsha256"], [helper["sha256"]])
        self.assertNotIn("provide", helper_info)
        self.assertEqual((out / "requested").read_text(), "debian-app\ndebian-local-helper\n")
        for info in (app_info, helper_info):
            self.assertEqual(hashlib.sha256((out / info["file"][0]).read_bytes()).hexdigest(), info["sha256"][0])

    def test_unversioned_or_older_provision_does_not_satisfy_version(self):
        app = self.local("app", Depends="virtual-api (>= 2)")
        for provides in ("virtual-api", "virtual-api (= 1.9)"):
            with self.subTest(provides=provides):
                helper = self.local("local-helper", "99", Provides=provides)
                with self.assertRaisesRegex(resolve.Unavailable, r"app needs virtual-api"):
                    self.choose(app, helper)

    def test_overridden_catalogue_provider_cannot_satisfy_dependency(self):
        self.add("archive-helper", "8", Provides="virtual-api (= 3)")
        app = self.local("app", Depends="virtual-api (>= 3)")
        for fields in ({}, {"Provides": "virtual-api (= 1)"}):
            with self.subTest(fields=fields):
                replacement = self.local("archive-helper", "1", **fields)
                with self.assertRaisesRegex(resolve.Unavailable, r"app needs virtual-api"):
                    self.choose(app, replacement)

    def test_overridden_catalogue_provider_falls_through_to_real_provider(self):
        self.add("archive-helper", "8", Provides="virtual-api (= 3)")
        self.add("other-helper", "2", Provides="virtual-api (= 3)")
        app = self.local("app", Depends="virtual-api (>= 3)")
        replacement = self.local("archive-helper", "1")
        chosen, needs, _ = self.choose(app, replacement)
        self.assertEqual(needs["app"], ["other-helper"])
        self.assertEqual(chosen["archive-helper"]["origin"], "file")
        self.assertEqual(chosen["other-helper"]["origin"], "test")

    def test_invalid_local_provides_is_not_a_satisfaction_claim(self):
        for field in ("virtual-api (>= 2)", "virtual-api | alt", "virtual-api:i386",
                      "virtual-api [amd64]", "virtual-api (= 1:bad)", "virtual-api (= 1-)", "virtual-api,"):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, "Provides"):
                self.local("local-helper", Provides=field)

    def test_catalogue_and_native_selection_unchanged(self):
        self.add("archive-helper", "8", Provides="virtual-api (= 3)")
        self.assertEqual(self.catalogue.provider("virtual-api", ">=", "3")["name"], "archive-helper")
        self.assertIsNone(self.catalogue.provider("virtual-api", ">>", "3"))
        app = self.local("app", Depends="virtual-api (>= 3), procps")
        helper = self.local("local-helper", Provides="procps")
        chosen, needs, native = self.choose(app, helper)
        self.assertEqual(needs["app"], ["archive-helper"])
        self.assertEqual(native, {"app": {"procps-ng"}})
        self.assertEqual(set(chosen), {"app", "local-helper", "archive-helper"})


class Choosing(Archive):
    def names(self, *wanted, i386=False):
        self.publish_all()
        chosen, needs, native = resolve.resolve(self.refresh(i386), wanted, "Test")
        return set(chosen), needs, native

    def test_choices(self):
        self.add("app", Depends="one | two, two, virtual, self:any (>= 1), bash, procps", Pre_Depends="libc6")
        self.add("one")
        self.add("two")
        self.add("self")
        self.add("real", Provides="virtual")
        self.add("libc6", version="2.41-1")
        chosen, needs, native = self.names("app")
        self.assertEqual(chosen, {"app", "two", "real", "self", "libc6"})
        self.assertEqual(set(needs["app"]), {"two", "real", "self", "libc6"})
        self.assertEqual(native, {"app": {"procps-ng"}})

    def test_drivers_of_the_graphics_card(self):
        """Debian only recommends them, and then a program would draw and decode on the processor."""
        drivers = {"libgl1-mesa-dri", "mesa-vulkan-drivers", "va-driver-all"}
        self.add("player", Depends="libva2, libgl1, libvulkan1")
        self.add("tool", Depends="libva2")
        for name in {"libgl1", "libvulkan1", "libva2"} | drivers:
            self.add(name)
        chosen, needs, _ = self.names("player")
        self.assertEqual(chosen - set(needs["player"]) - {"player"}, drivers)
        self.assertEqual(needs["libva2"], ["va-driver-all"])
        # A tool for the command line does not bring them: with them comes all that draws.
        chosen, needs, _ = self.names("tool")
        self.assertEqual((chosen, needs["libva2"]), ({"tool", "libva2"}, []))

    def test_old_names(self):
        self.add("app", Depends="libgdk-pixbuf2.0-0, gconf2, libappindicator3-1 | libappindicator1")
        self.add("libgdk-pixbuf-2.0-0")
        self.add("libayatana-appindicator3-1")
        chosen, needs, _ = self.names("app")
        self.assertEqual(chosen, {"app", "libgdk-pixbuf-2.0-0", "libayatana-appindicator3-1"})
        self.assertEqual(set(needs["app"]), chosen - {"app"})

    def test_menu_entry_in_a_package_of_its_own(self):
        self.add("other-data")
        self.add("other")
        self.add("program", Depends="program-common")
        self.add("program-common")
        self.publish("one", extra={"main/dep11/Components-amd64.yml.xz": lzma.compress(PROGRAMS.replace("Package: plain", "Package: program-common").encode())})
        self.publish("one-security")
        chosen, needs, _ = resolve.resolve(self.refresh(), ["program-common", "other-data"], "Test")
        self.assertEqual(set(chosen), {"program", "program-common", "other-data"})
        self.assertEqual(needs["program-common"], ["program"])

    def test_versions(self):
        self.add("app", Depends="lib (>= 2)")
        self.add("lib")
        with self.assertRaisesRegex(resolve.Unavailable, r"app needs lib \(>= 2\)"):
            self.names("app")
        self.add("lib", version="2.1-1", suite="one-security")
        self.assertEqual(self.names("app")[0], {"app", "lib"})

    def test_what_is_refused(self):
        self.add("bash")
        for name, why in (("bash", "itself"), ("nothing", "no package"), ("../x", "not the name")):
            with self.subTest(name), self.assertRaisesRegex(resolve.Unavailable, why):
                self.names(name)

    def test_32_bit(self):
        """A 32-bit package gets 32-bit libraries, and shares what serves both."""
        self.add("app", Architecture="i386", Depends="lib (>= 1), data, tool, virtual, bash, procps")
        for arch in ("amd64", "i386"):
            self.add("lib", Architecture=arch, Depends="libx11-6")
            self.add("libx11-6", Architecture=arch)
            self.add("real", Architecture=arch, Provides="virtual")
            self.add("xwayland", Architecture=arch)
        self.add("data", Architecture="all", Depends="tool")
        self.add("tool", Multi_Arch="foreign", Depends="lib")
        self.add("wine")
        self.add("wine32", Architecture="i386", Depends="lib")
        chosen, needs, native = self.names("i386-app", i386=True)
        self.assertEqual(chosen, {"i386-app", "i386-lib", "i386-libx11-6", "i386-real", "data", "tool", "lib", "libx11-6", "xwayland"})
        self.assertEqual(native, {"i386-app": {"procps-ng"}})
        self.assertEqual(set(self.names("wine", i386=True)[0]), {"wine", "i386-wine32", "i386-lib", "i386-libx11-6", "xwayland"})
        self.assertEqual(set(self.names("wine")[0]), {"wine"})
        with self.assertRaisesRegex(resolve.Unavailable, "no package"):
            self.names("i386-app")
        # One may ask for the other kind by name
        self.add("both", Depends="lib:i386, real:native")
        self.add("back", Architecture="i386", Depends="lib:amd64 (>= 1), real:any")
        self.add("newer", Depends="lib:i386 (>= 9) | absent:i386")
        self.assertEqual(self.names("both", i386=True)[1]["both"], ["real", "i386-lib"])
        self.assertEqual(set(self.names("i386-back", i386=True)[1]["i386-back"]), {"lib", "i386-real"})
        with self.assertRaisesRegex(resolve.Unavailable, "newer needs i386-lib .>= 9. | i386-absent") as e:
            self.names("newer", i386=True)
        self.assertTrue(e.exception.wide)

    def test_the_first_list_waits_for_somebody(self):
        from unittest import mock
        root = self.t / "fresh"
        self.assertFalse(helper.used(root))
        for path in ("var/cache/quarry-debian/catalogue.db", "var/lib/quarry/installed/debian-x/info"):
            with self.subTest(path):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).touch()
                self.assertTrue(helper.used(root))
                (root / path).unlink()
                (root / path).parent.rmdir()
        with mock.patch.object(helper.os, "geteuid", lambda: 0), mock.patch.object(helper, "used", lambda: False), \
                mock.patch.object(helper.pwd, "getpwnam", side_effect=AssertionError), mock.patch.dict(os.environ, QUARRY_AUTOMATIC="1"):
            self.assertEqual(helper.main("sync"), 0)

    def test_x_server_of_a_program_alone(self):
        """Debian's Xwayland ends at once without EGL and its driver, but does not say that it needs them."""
        for arch in ("amd64", "i386"):
            self.add("client", Architecture=arch, Depends="libx11-6")
            self.add("libx11-6", Architecture=arch)
            self.add("xwayland", Architecture=arch)
            self.add("libegl1", Architecture=arch)
            self.add("libegl-mesa0", Architecture=arch)
        server = {"xwayland", "libegl1", "libegl-mesa0"}
        for name, i386, more in (("xwayland", False, set()), ("client", False, {"libx11-6"}), ("i386-client", True, {"i386-libx11-6"})):
            with self.subTest(name):  # one server, a 64-bit one, and the index of i386 only for a program of i386
                chosen, needs, _ = self.names(name, i386=i386)
                self.assertEqual(chosen, {name} | server | more)
                self.assertIn("libegl1", needs["xwayland"])
                self.assertIn("libegl-mesa0", needs["libegl1"])

    def test_circles(self):
        self.add("a", Depends="b")
        self.add("b", Depends="a")
        self.assertEqual(self.names("a")[0], {"a", "b"})


class Whole(Archive):
    """The worker as the helper runs it, and quarry on what it makes."""
    def setUp(self):
        super().setUp()
        self.root, self.work = self.t / "root", self.t / "work"
        self.repo = self.root / "var/lib/quarry-debian/repo"
        for d in (self.work, self.repo, self.root / "var/lib/quarry/installed", self.root / "etc/quarry.d"):
            d.mkdir(parents=True)
        self.add("app", {"usr/bin/app": (b"1", 0o755), "etc/app.conf": b"1"}, Depends="lib")
        self.add("lib", {"usr/lib/x86_64-linux-gnu/libx.so.1": b"1"})
        self.publish_all()

    def worker(self, *args, ok=True, first=""):
        dist = (self.dist.title, self.dist.origin, self.dist.keyring, self.dist.sources, self.dist.components)
        code = (f"import sys, json; sys.path.insert(0, {str(TOP / 'src/debian')!r}); import distributions as d, worker\n"
                f"D = d.Distribution(*json.loads({json.dumps(json.dumps(dist))})); d.configured = lambda p: ('test', D)\n"
                f"work = worker.Work; worker.Work = lambda: work(root={str(self.root)!r})\n"
                f"{first}\n"
                "try: worker.main(sys.argv[1], sys.argv[2:])\nexcept (worker.Unavailable, ValueError, OSError) as e: sys.exit(str(e))")
        r = subprocess.run([sys.executable, "-c", code, *map(str, args)], cwd=self.work, capture_output=True, text=True,
                           env=dict(os.environ, PATH=f"{Path(os.environ.get('QUARRY', '/')).parent}:{os.environ['PATH']}", ASAN_OPTIONS="detect_leaks=0"))
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        self.out = r.stdout + r.stderr
        for f in (self.work / "out").iterdir() if ok else ():
            if not f.is_symlink():
                shutil.copy(f, self.repo / f.name)
        return self.out

    def index(self):
        return re.findall(r"^name = (.*)\nversion = (.*)$", (self.repo / "andesite.db").read_text(), re.M)

    def test_prepare(self):
        self.worker("prepare", "app")
        self.assertEqual(self.index(), [("debian-app", "1.0-1"), ("debian-lib", "1.0-1")])
        self.assertEqual(list((self.work / "debs").iterdir()), [])
        self.assertIn("no package", self.worker("prepare", "nothing", ok=False))

    def test_downloaded_file(self):
        f = deb(self.work / "local.deb", {"Package": "extra", "Version": "3", "Architecture": "amd64", "Depends": "lib"}, {"opt/extra/x": b"x"})
        self.worker("prepare", f.name)
        self.assertEqual(self.index(), [("debian-extra", "3-0"), ("debian-lib", "1.0-1")])
        self.assertEqual((self.repo / "requested").read_text(), "debian-extra\n")
        for control in ({"Package": "x", "Version": "1", "Architecture": "arm64"}, {"Package": "../x", "Version": "1", "Architecture": "amd64"}, {"Package": "x"}):
            deb(f, control, {})
            self.worker("prepare", f.name, ok=False)

    def test_32_bit(self):
        """The long list of 32-bit packages is only there while something needs it."""
        self.add("lib", {"usr/lib/i386-linux-gnu/libx.so.1": b"32", "usr/lib/liby.so.1": b"32", "usr/share/doc/lib/copyright": b"c"}, Architecture="i386")
        self.add("small", {"usr/games/small": (b"32", 0o755)}, Architecture="i386", Depends="lib")
        self.publish("one")
        db = lambda: archive.Catalogue(self.work / "catalogue.db")
        self.worker("prepare", "app")
        self.assertFalse(db().has_i386())
        self.worker("prepare", "i386-small")
        self.assertEqual(self.index(), [("debian-i386-lib", "1.0-1"), ("debian-i386-small", "1.0-1")])
        self.assertIn("\nlicense = see /usr/share/doc/small/copyright\n", (self.repo / "andesite.db").read_text())
        files = subprocess.run(["tar", "-I", "zstd -dq", "-xOf", str(self.repo / "debian-i386-lib-1.0-1.x86_64.qpk"), ".FILES"], capture_output=True, text=True).stdout
        self.assertEqual(re.findall(r"\S+\.so\.1", files), ["usr/lib/i386-linux-gnu/libx.so.1", "usr/lib/i386-linux-gnu/liby.so.1"])
        f = deb(self.work / "local.deb", {"Package": "game", "Version": "1", "Architecture": "i386", "Depends": "lib"}, {"opt/game/x": b"x"})
        self.worker("prepare", f.name)
        self.assertEqual((self.repo / "requested").read_text(), "debian-i386-game\n")
        self.assertTrue(db().has_i386())
        self.worker("sync")
        self.assertFalse(db().has_i386())
        f = deb(self.work / "local.deb", {"Package": "launcher", "Version": "1", "Architecture": "amd64", "Depends": "lib:i386"}, {"opt/launcher/x": b"x"})
        self.worker("prepare", f.name)  # a 64-bit one that names a 32-bit one
        self.assertEqual(self.index(), [("debian-i386-lib", "1.0-1"), ("debian-launcher", "1-0")])
        self.worker("sync")
        self.worker("prepare", "runtime32")  # nothing of that list is in this archive
        self.assertEqual(self.index(), [("debian-runtime32", "1-1")])

    def test_interrupted(self):
        self.worker("prepare", "lib")
        before = self.index()
        for where in ("worker.download", "worker.unpack", "worker.write", "work.index"):
            with self.subTest(where):
                self.worker("prepare", "app", ok=False, first=f"import os; {where} = lambda *a, **k: os.kill(os.getpid(), 9)")
                self.assertEqual(self.index(), before)
        (self.work / "debs/old_1.0.deb").write_bytes(b"")
        self.worker("prepare", "app")
        self.assertEqual(self.index(), [("debian-app", "1.0-1"), ("debian-lib", "1.0-1")])
        self.assertEqual(list((self.work / "debs").iterdir()), [])

    def test_superseded_packages(self):
        self.worker("prepare", "lib")
        (self.www / "pool/app_1.0-1.deb").unlink()
        self.add("app", version="1.1-1")
        self.publish("one")
        self.worker("prepare", "app")
        self.assertIn(("debian-app", "1.1-1"), self.index())

    @unittest.skipUnless(os.environ.get("QUARRY"), "QUARRY is not set")
    def test_with_quarry(self):
        quarry = lambda *a: subprocess.run([os.environ["QUARRY"], "--root", str(self.root), "--yes", "--no-sync", *map(str, a)], capture_output=True, text=True,
                                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
        helper = self.t / "helper"
        helper.write_text("#!/bin/sh\n:\n")
        helper.chmod(0o755)
        (self.root / "etc/quarry.d/debian.repo").write_text(f"url = file://{self.repo}\nsignature = optional\nforeign = debian\nhelper = {helper}\n")
        self.worker("prepare", "app")
        r = quarry("install", "debian-app")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.root / "usr/bin/app").read_text(), "1")
        # a newer version and a new dependency arrive as an ordinary update
        self.worker("sync")
        self.assertEqual(self.index(), [])
        self.add("app", {"usr/bin/app": (b"2", 0o755)}, version="1.0-1+deb13u1", suite="one-security", Depends="lib, more")
        self.add("more", suite="one-security")
        self.publish("one-security")
        self.worker("sync")
        self.assertEqual(self.index(), [("debian-app", "1.0-1+deb13u1"), ("debian-more", "1.0-1")])
        # installing something else meanwhile does not lose the update
        self.add("third")
        self.publish("one")
        self.worker("sync")
        self.worker("prepare", "third")
        self.assertEqual(len(self.index()), 3)
        r = quarry("upgrade")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((self.root / "usr/bin/app").read_text(), "2")
        r = quarry("remove", "--autoremove", "debian-app")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertFalse((self.root / "usr").exists(), [str(p) for p in self.root.rglob("*")][:20])


if __name__ == "__main__":
    with contextlib.suppress(KeyboardInterrupt):
        unittest.main()
