#!/usr/bin/env python3
"""Software opens local package files by content, even without a lowercase suffix.

usage: test_file_types.py BUILD    (BUILD is a src/shell build directory)

Needs what test_file_install.py needs. A real zstd-compressed qpk and a real ar .deb
are copied to uppercase and suffixless names, and small scripts stand in for quarry,
quarry-debian and andesite-appimage.
"""
import ctypes
import ctypes.util
import gzip
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile
import time

HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]


def zstd_compress(data):
    lib = ctypes.CDLL(ctypes.util.find_library("zstd"))
    lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
    lib.ZSTD_compressBound.restype = ctypes.c_size_t
    lib.ZSTD_compress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
    lib.ZSTD_compress.restype = ctypes.c_size_t
    lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
    lib.ZSTD_isError.restype = ctypes.c_uint
    out = ctypes.create_string_buffer(lib.ZSTD_compressBound(len(data)))
    size = lib.ZSTD_compress(out, len(out), data, len(data), 1)
    if lib.ZSTD_isError(size):
        raise RuntimeError("zstd compression failed")
    return out.raw[:size]


def tar_bytes(files):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in files:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o644
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def qpk_fixture(name):
    info = f"name = {name}\nversion = 1.0-1\narch = x86_64\nsummary = a package\nsize = 0\n".encode()
    return zstd_compress(tar_bytes([(".PKGINFO", info), (".FILES", b"")]))


def ar_member(name, data):
    header = (f"{name:<16}{0:<12}{0:<6}{0:<6}{'100644':<8}{len(data):<10}`\n").encode()
    return header + data + (b"\n" if len(data) % 2 else b"")


def deb_fixture(package):
    control = (f"Package: {package}\nVersion: 1.0-1\nArchitecture: all\n"
               "Maintainer: Test <test@example.org>\nDescription: test package\n").encode()
    members = [
        ("debian-binary", b"2.0\n"),
        ("control.tar.gz", gzip.compress(tar_bytes([("./control", control)]))),
        ("data.tar.gz", gzip.compress(tar_bytes([]))),
    ]
    return b"!<arch>\n" + b"".join(ar_member(name, data) for name, data in members)


QUARRY = r"""#!/bin/sh
case "$*" in
  *HarborTool.Qpk*) printf 'name = uppertool\nversion = 1.0-1\nsize = 18\nsummary = Upper QPK summary\n' ;;
  *downloaded-qpk*) printf 'name = renamedtool\nversion = 2.0-1\nsize = 20\nsummary = Renamed QPK summary\n' ;;
  *) exit 1 ;;
esac
"""

QUARRY_DEBIAN = r"""#!/bin/sh
shift # --porcelain
case "$1" in
apps) printf 'source\tDebian 13\n'
      printf 'app\tdebian-harbor\tharbor.desktop\tHarbor Paint\tDraw harbours\tGraphics;\tharbor\n' ;;
info) case "$*" in
        *HarborPaint.DEB*) printf 'name\tdebian-upperdeb\nversion\t1.0-1\nsummary\tUpper Debian summary\nsource\tDebian 13, trixie\ndownload\t1000000\ndisk\t3000000\npackages\t1\nproblem\t\n' ;;
        *downloaded-deb*) printf 'name\tdebian-renameddeb\nversion\t2.0-1\nsummary\tRenamed Debian summary\nsource\tDebian 13, trixie\ndownload\t1200000\ndisk\t3200000\npackages\t1\nproblem\t\n' ;;
        *) exit 1 ;;
      esac ;;
esac
"""

APPIMAGE = r"""#!/bin/sh
shift # --porcelain
case "$1" in
list) printf 'app\tappimage-sail\tappimage-sail.desktop\tSail\tGo out\tUtility;\tsail\t2.0\t5000000\n' ;;
info) printf 'kind\tappimage\nid\tsail\nname\tSail\nversion\t2.0\nsize\t4000000\n' ;;
esac
"""


def driver(result):
    sys.path.insert(0, str(TOP / "tests/accessibility"))
    import atspi

    bus = atspi.Bus(os.environ["DBUS_SESSION_BUS_ADDRESS"])
    cases = json.loads(os.environ["FILE_TYPES_CASES"])
    software_bin = os.environ["SOFTWARE_BIN"]
    steps = []

    def pid():
        for _ref, p in bus.programs():
            try:
                if b"andesite-software" in Path(f"/proc/{p}/cmdline").read_bytes():
                    return p
            except OSError:
                continue
        return None

    def tree():
        p = pid()
        if not p:
            return []
        try:
            return [n for n in bus.tree(p, seconds=3).walk() if n.has(atspi.SHOWING)]
        except TimeoutError:
            return []

    def see(title, summary, seconds=12):
        end = time.time() + seconds
        names = []
        while time.time() < end:
            nodes = tree()
            names = [n.name for n in nodes if n.name]
            has_title = any(title in n for n in names)
            has_summary = any(summary in n for n in names)
            install = any(n.role == "button" and n.name == "Install" for n in nodes)
            if has_title and has_summary and install:
                steps.append(title)
                return
            time.sleep(0.15)
        raise AssertionError(f"{title!r}, {summary!r} and Install did not appear; there is {names}")

    try:
        for index, case in enumerate(cases):
            if index:
                subprocess.Popen([software_bin, case["path"]])
            see(case["title"], case["summary"])
        outcome = {"ok": True, "steps": steps}
    except AssertionError as e:
        outcome = {"ok": False, "error": f"{e}; after {steps}"}
    Path(result).write_text(json.dumps(outcome))
    p = pid()
    if p:
        os.kill(p, 15)
    return 0 if outcome["ok"] else 2


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "--driver":
        return driver(sys.argv[2])
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    build = Path(sys.argv[1]).resolve()
    app = build / "software/andesite-software"
    if not app.is_file():
        print(f"no {app}; build src/shell first", file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory(prefix="andesite-software-test.") as temp:
        temp = Path(temp)
        bindir, result = temp / "bin", temp / "result"
        bindir.mkdir()
        for name, text in (("quarry", QUARRY), ("quarry-debian", QUARRY_DEBIAN), ("andesite-appimage", APPIMAGE)):
            path = bindir / name
            path.write_text(text)
            path.chmod(0o755)
        paths = {
            "upper_qpk": temp / "HarborTool.Qpk",
            "renamed_qpk": temp / "downloaded-qpk",
            "upper_deb": temp / "HarborPaint.DEB",
            "renamed_deb": temp / "downloaded-deb",
        }
        paths["upper_qpk"].write_bytes(qpk_fixture("uppertool"))
        paths["renamed_qpk"].write_bytes(qpk_fixture("renamedtool"))
        paths["upper_deb"].write_bytes(deb_fixture("harbor-upper"))
        paths["renamed_deb"].write_bytes(deb_fixture("harbor-renamed"))
        cases = [
            {"path": str(paths["upper_qpk"]), "title": "uppertool", "summary": "Upper QPK summary"},
            {"path": str(paths["renamed_qpk"]), "title": "renamedtool", "summary": "Renamed QPK summary"},
            {"path": str(paths["upper_deb"]), "title": "upperdeb", "summary": "Upper Debian summary"},
            {"path": str(paths["renamed_deb"]), "title": "renameddeb", "summary": "Renamed Debian summary"},
        ]
        env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", MOCK_LIVE="1", NO_AT_BRIDGE="0",
                   SOFTWARE_BIN=str(app), FILE_TYPES_CASES=json.dumps(cases),
                   SHELL_CMD=f"{sys.executable} -B {Path(__file__).resolve()} --driver {result}")
        run = subprocess.run([str(TOP / "tests/mock/run"), str(build), str(app), cases[0]["path"]],
                             cwd=TOP, env=env, text=True, capture_output=True, timeout=120)
        try:
            outcome = json.loads(result.read_text())
        except (OSError, ValueError):
            print(f"driver did not finish\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
        if not outcome.get("ok"):
            print(f"failed: {outcome}\n{run.stdout}\n{run.stderr}", file=sys.stderr)
            return 1
    print("software package file type detection passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
