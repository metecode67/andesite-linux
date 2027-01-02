#!/usr/bin/python3 -I
"""andesite-appimage: unpacks an AppImage once, puts it into Start, and takes it away again.

Everything happens as the user and in the user's own directories. An unpacked program starts
faster than one in an image, and needs no FUSE. Nobody signs AppImages: Software says so, and
asks, before "add" or "start" is called for a new one."""
import argparse
import contextlib
import errno
import fcntl
import fnmatch
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from urllib.request import Request, urlopen

DATA = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share")
CACHE = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "andesite/appimage"
APPS, ENTRIES = DATA / "andesite/appimages", DATA / "applications"
LOADERS = {"/lib64/ld-linux-x86-64.so.2": "runtime", "/lib/ld-linux.so.2": "runtime32"}  # and the package debian-… that has it
ID = r"[a-z0-9][a-z0-9-]{0,63}"


class Elf:
    """What can be told from the first bytes of a program."""
    def __init__(self, path):
        with open(path, "rb") as f:
            head = f.read(64)
            if len(head) < 64 or head[:4] != b"\x7fELF":
                raise ValueError("This file is not a program.")
            kind = head[4:6], struct.unpack_from("<H", head, 18)[0]
            if kind not in ((b"\2\1", 62), (b"\1\1", 3)):
                raise ValueError("This program was made for another kind of computer.")
            self.small = kind[1] == 3  # 32 bits
            phoff, shoff = struct.unpack_from("<II", head, 28) if self.small else struct.unpack_from("<QQ", head, 32)
            phsize, phnum, shsize, shnum, names = struct.unpack_from("<HHHHH", head, 42 if self.small else 54)
            self.image = head[8:10] == b"AI" and head[10]
            self.end = shoff + shsize * shnum  # an AppImage's file system begins here
            f.seek(phoff)
            table = f.read(phsize * phnum)
            self.interpreter, self.update = "", ""
            for i in range(phnum):
                if len(table) >= (i + 1) * phsize and struct.unpack_from("<I", table, i * phsize)[0] == 3:
                    offset, size = (struct.unpack_from("<I" if self.small else "<Q", table, i * phsize + at)[0] for at in ((4, 16) if self.small else (8, 32)))
                    f.seek(offset)
                    self.interpreter = f.read(min(size, 4096)).rstrip(b"\0").decode("utf-8", "replace")
            if self.image:
                self.update = self._section(f, shoff, shsize, shnum, names, b".upd_info")

    def _section(self, f, shoff, shsize, shnum, names, wanted):
        if shsize != (40 if self.small else 64) or names >= shnum:
            return ""
        f.seek(shoff)
        table = f.read(shsize * shnum)
        sections = [struct.unpack_from("<IIIIII" if self.small else "<IIQQQQ", table, i * shsize) for i in range(len(table) // shsize)]
        f.seek(sections[names][4])
        strings = f.read(min(sections[names][5], 1 << 20))
        for name, _, _, _, offset, size in sections:
            if strings[name:strings.find(b"\0", name)] == wanted:
                f.seek(offset)
                return f.read(min(size, 4096)).split(b"\0")[0].decode("utf-8", "replace").strip()
        return ""


def missing(elf, kind):
    """The package with the libraries that such a program expects, without "debian-", if it is not here."""
    loader = elf.interpreter if kind == "program" else list(LOADERS)[elf.small]
    return LOADERS[loader] if loader in LOADERS and not os.path.exists(loader) else ""


def unsquash(elf, path, dest, *files, options=()):
    return subprocess.run(["unsquashfs", "-no-progress", "-no-xattrs", "-f", *options, "-o", str(elf.end), "-d", str(dest), str(path), *files],
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)


def entry(text):
    """The keys of [Desktop Entry], without translations."""
    out, here = {}, False
    for line in text.splitlines():
        if line.startswith("["):
            here = line.strip() == "[Desktop Entry]"
        elif here and re.match(r"[A-Za-z0-9-]+\s*=", line):
            k, _, v = line.partition("=")
            out.setdefault(k.strip(), re.sub(r"[\x00-\x1f\x7f]", " ", v.strip()))
    return out


def inside(tree, path):
    """`path` with links followed, or None if they lead out of the tree."""
    real = Path(os.path.realpath(path))
    return real if real.is_relative_to(os.path.realpath(tree)) and real.is_file() else None


def describe(tree):
    """(desktop file, its keys, icon) of an unpacked AppImage."""
    files = sorted(p for p in tree.glob("*.desktop") if inside(tree, p))
    if not files:
        raise ValueError("This AppImage has no description of its program.")
    keys = entry(inside(tree, files[0]).read_text("utf-8", "replace"))
    if not keys.get("Name"):
        raise ValueError("This AppImage has no name.")
    name = os.path.basename(keys.get("Icon", ""))
    icon = next((i for n in (name + ".svg", name + ".png", ".DirIcon") if n[0] != "." or n == ".DirIcon" if (i := inside(tree, tree / n))), None)
    return files[0], keys, icon


def image_type(icon):
    head = icon.read_bytes()[:256]
    return ".png" if head[:4] == b"\x89PNG" else ".svg" if b"<svg" in head or b"<?xml" in head else ".png"


def name_of(keys):
    slug = re.sub(r"[^a-z0-9]+", "-", keys["Name"].lower()).strip("-")[:64].strip("-")
    return slug or "app-" + hashlib.sha256(keys["Name"].encode()).hexdigest()[:12]


def known():
    out = {}
    for p in sorted(APPS.glob("*/info.json")):
        try:
            out[p.parent.name] = json.loads(p.read_text())
        except (OSError, ValueError):
            continue
    return out


def installed_from(path):
    """The id of the program that was added from this very file."""
    st, digest = os.stat(path), None
    for i, info in known().items():
        if info["size"] != st.st_size:
            continue
        if info["file"] == str(path) and info["mtime"] == st.st_mtime_ns:
            return i
        digest = digest or sha256(path)
        if info["sha256"] == digest:
            return i
    return None


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def peek(path):
    """Describes an AppImage without unpacking all of it. The icon goes to the cache."""
    elf = Elf(path)
    if elf.image == 1:
        raise ValueError("This AppImage has an old format that is no longer supported.")
    if not elf.image:
        return elf, dict(kind="program", name=path.name, icon="", version="", summary="")
    with tempfile.TemporaryDirectory(prefix="andesite-appimage.") as t:
        tree = Path(t) / "tree"
        r = unsquash(elf, path, tree, "*.desktop", ".DirIcon", "*.svg", "*.png")
        if not tree.is_dir():
            raise ValueError("This AppImage is damaged." if r.returncode else "This AppImage is empty.")
        # links at the top lead to the real files below
        links = [os.path.normpath(os.path.join(os.path.dirname(p), os.readlink(p))) for p in tree.iterdir() if p.is_symlink()]
        for _ in range(4):
            links = [os.path.relpath(x, tree) for x in links if x.startswith(str(tree) + "/") and not os.path.lexists(x)]
            if not links:
                break
            unsquash(elf, path, tree, *links, options=("-no-wildcards",))
            links = [os.path.normpath(os.path.join(os.path.dirname(tree / x), os.readlink(tree / x))) for x in links if os.path.islink(tree / x)]
        _, keys, icon = describe(tree)
        shown = ""
        if icon:
            CACHE.mkdir(parents=True, exist_ok=True)
            shown = CACHE / (name_of(keys) + image_type(icon))
            shutil.copyfile(icon, shown)
        return elf, dict(kind="appimage", name=keys["Name"], icon=str(shown), version=keys.get("X-AppImage-Version", ""), summary=keys.get("Comment", ""),
                         id=name_of(keys))


def quoted(path):
    return '"' + re.sub(r'(["`$\\])', r"\\\1", str(path)).replace("\\", "\\\\").replace("%", "%%") + '"'


def new_entry(text, run, icon):
    """The program's own desktop entry, starting what was unpacked."""
    out = []
    for line in text.splitlines():
        k = line.partition("=")[0].strip()
        if k in ("TryExec", "DBusActivatable", "X-AppImage-Integrate", "Path", "Hidden", "NoDisplay", "OnlyShowIn", "NotShowIn"):
            continue
        if k == "Exec":
            value = line.partition("=")[2].strip()
            m = re.match(r'\s*("(?:[^"\\]|\\.)*"|\S+)\s*(.*)', value)
            line = f"Exec={quoted(run)} {m[2] if m else ''}".rstrip()
        elif k == "Icon":
            line = f"Icon={icon}"
        out.append(line)
    return "\n".join(out) + "\n"


def add(path, source=""):
    elf, about = peek(path)
    if about["kind"] != "appimage":
        raise ValueError("This is a program without a description, so it cannot be put into Start.")
    APPS.mkdir(parents=True, exist_ok=True)
    with alone():
        return _add(path, source, elf, about)


@contextlib.contextmanager
def alone():
    """One change at a time."""
    fd = os.open(APPS, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        os.close(fd)


def exchange(a, b):
    """Two directories change places in one step, so that the program is never missing (renameat2)."""
    import ctypes  # only needed here
    libc, here = ctypes.CDLL(None, use_errno=True), ctypes.c_long(-100)
    if libc.syscall(ctypes.c_long(316), here, os.fsencode(a), here, os.fsencode(b), ctypes.c_long(2)):
        raise OSError(ctypes.get_errno(), os.strerror(ctypes.get_errno()), str(b))


def put(new, home):
    """Puts a directory at its place. What was there is at `new` or gone afterwards, and still there if this fails."""
    if not home.exists():
        os.rename(new, home)
        return
    try:
        exchange(new, home)
    except OSError as e:
        if e.errno not in (errno.EINVAL, errno.ENOSYS, errno.ENOTSUP, errno.EXDEV):
            raise
        # Some network file systems cannot do that
        old = Path(tempfile.mkdtemp(prefix=".new-", dir=APPS)) / "old"
        os.rename(home, old)
        try:
            os.rename(new, home)
        except BaseException:
            os.rename(old, home)
            raise
        finally:
            shutil.rmtree(old.parent, ignore_errors=True)


def tidy():
    """Clears away what an interrupted attempt left. An "old" there may be the only copy of a program."""
    for left in APPS.glob(".new-*"):
        with contextlib.suppress(OSError, ValueError, KeyError):
            os.rename(left / "old", APPS / json.loads((left / "old/info.json").read_text())["id"])  # fails if there is one
        shutil.rmtree(left, ignore_errors=True)


def _add(path, source, elf, about):
    tidy()
    new = Path(tempfile.mkdtemp(prefix=".new-", dir=APPS))
    try:
        r = unsquash(elf, path, new / "app")
        if r.returncode or not (new / "app/AppRun").exists():
            raise ValueError("The disk is full." if "space" in r.stderr else "This AppImage is damaged.")
        os.chmod(new / "app", 0o755)
        os.chmod(new, 0o755)
        desktop, keys, icon = describe(new / "app")
        i = name_of(keys)
        home = APPS / i
        if icon:
            shutil.copyfile(icon, new / ("icon" + image_type(icon)))
        text = inside(new / "app", desktop).read_text("utf-8", "replace")
        shown = home / ("icon" + image_type(icon)) if icon else "application-x-executable"
        # Electron's own way out when there are no 3D graphics, as in many virtual machines, can end without a window
        software = 'case $LIBGL_ALWAYS_SOFTWARE in ""|0|[Nn]|[Nn][Oo]|[Ff]|[Ff][Aa][Ll][Ss][Ee]) ;; *) set -- --disable-gpu "$@" ;; esac\n' if any((new / "app").rglob("chrome_100_percent.pak")) else ""
        (new / "run").write_text(f'#!/bin/sh\n# Starts {re.sub("[^ -~]", "?", keys["Name"])}\nexport APPDIR={shell(home / "app")} OWD="$PWD" ARGV0={shell(path.name)}\n'
                                 ': "${ELECTRON_OZONE_PLATFORM_HINT:=auto}"; export ELECTRON_OZONE_PLATFORM_HINT\nunset APPIMAGE\n'
                                 f'{software}exec "$APPDIR/AppRun" "$@"\n')
        os.chmod(new / "run", 0o755)
        st = os.stat(path)
        info = about | dict(id=i, icon=str(shown), file=str(path), size=st.st_size, mtime=st.st_mtime_ns, sha256=sha256(path), update=elf.update, source=source,
                            disk=sum(p.lstat().st_size for p in new.rglob("*")), categories=keys.get("Categories", ""))
        (new / "info.json").write_text(json.dumps(info, indent=1))
        put(new, home)
    finally:
        shutil.rmtree(new, ignore_errors=True)
    ENTRIES.mkdir(parents=True, exist_ok=True)
    tmp = ENTRIES / f".appimage-{i}.desktop.new"
    tmp.write_text(new_entry(text, home / "run", shown))
    os.rename(tmp, ENTRIES / f"appimage-{i}.desktop")
    refresh()
    return i


def shell(s):
    return "'" + str(s).replace("'", "'\\''") + "'"


def refresh():
    if shutil.which("update-desktop-database"):
        subprocess.run(["update-desktop-database", "-q", str(ENTRIES)], stderr=subprocess.DEVNULL)


def remove(i):
    with alone():
        (ENTRIES / f"appimage-{i}.desktop").unlink(missing_ok=True)
        gone = Path(tempfile.mkdtemp(prefix=".new-", dir=APPS))
        os.rename(APPS / i, gone / "removed")  # not "old", which would come back
        shutil.rmtree(gone, ignore_errors=True)
    refresh()


def newer(info):
    """(address, sha256, name) of a newer AppImage where this one says that they are, or None."""
    kind, *f = info["update"].split("|")
    if kind != "gh-releases-zsync" or len(f) != 4 or not all(re.fullmatch(r"[A-Za-z0-9_.-]+", x) for x in f[:3]):
        raise ValueError("This AppImage does not say where its updates are. Download a newer one and open it.")
    channel = f[2]
    listed = channel in ("latest-all", "latest-pre")
    suffix = "?per_page=100" if listed else "/latest" if channel == "latest" else "/tags/" + channel
    with urlopen(Request(f"https://api.github.com/repos/{f[0]}/{f[1]}/releases{suffix}", headers={"Accept": "application/vnd.github+json"}), timeout=30) as r:
        raw = r.read((8 << 20) + 1)
    if len(raw) > 8 << 20:
        raise ValueError("The update response is too large.")
    release = json.loads(raw)
    if listed:
        # Follow AppImage's explicit prerelease-aware channels, in the list
        # order returned by GitHub, with one bounded page. Never substitute
        # stable for a prerelease or an older release for a missing asset.
        if not isinstance(release, list) or len(release) > 100 or any(
                not isinstance(item, dict) or type(item.get("draft")) is not bool or
                type(item.get("prerelease")) is not bool for item in release):
            raise ValueError("The place for updates returned unexpected release information.")
        release = next((item for item in release if not item["draft"] and
                        (channel == "latest-all" or item["prerelease"])), None)
        if release is None:
            raise ValueError("The place for updates has no matching release on its first page.")
        if not isinstance(release.get("assets"), list):
            raise ValueError("The place for updates returned unexpected release information.")
    assets = release["assets"]
    for a in assets:
        digest = (a.get("digest") or "").removeprefix("sha256:")
        if fnmatch.fnmatchcase(a["name"], f[3].removesuffix(".zsync")) and re.fullmatch(r"[0-9a-f]{64}", digest):
            return None if digest == info["sha256"] else (a["browser_download_url"], digest, a["name"], a["size"])
    raise ValueError("The place for updates has no AppImage for this computer.")


def update(i):
    found = newer(known()[i])
    if not found:
        return False
    url, digest, name, _ = found
    if not url.startswith("https://github.com/"):
        raise ValueError("The update is not where it should be.")
    CACHE.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=CACHE) as t:
        path = Path(t) / os.path.basename(name)
        subprocess.run(["curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "-o", str(path), "--", url], check=True)
        if sha256(path) != digest:
            raise ValueError("The download is damaged.")
        if name_of({"Name": peek(path)[1]["name"]}) != i:
            raise ValueError("The update is for another program.")
        add(path, source=url)
    return True


def main():
    ap = argparse.ArgumentParser(prog="andesite-appimage", description="Adds AppImages to Start and removes them.")
    ap.add_argument("--porcelain", action="store_true", help="tab-separated lines for programs")
    sub = ap.add_subparsers(dest="action", required=True)
    for action, arg, text in (("open", "file", "start the program; ask first if it is new"), ("start", "file", "start the program"),
                              ("info", "what", "describe a file, or a program in Start"), ("add", "file", "put an AppImage into Start"),
                              ("check", "id", "is there an update?"), ("update", "id", "get the update"), ("remove", "id", "take it away"), ("list", "", "those in Start")):
        p = sub.add_parser(action, help=text)
        if arg:
            p.add_argument(arg)
        if action in ("open", "start"):
            p.add_argument("args", nargs=argparse.REMAINDER)
    o = ap.parse_args()
    here = known()
    if "id" in o and (not re.fullmatch(ID, o.id) or o.id not in here):
        raise ValueError(f"There is no {o.id} in Start.")
    if o.action == "list":
        for i, a in here.items():
            print("\t".join(("app", f"appimage-{i}", f"appimage-{i}.desktop", a["name"], a["summary"], a.get("categories", ""), a["icon"], a["version"], str(a["disk"])))
                  if o.porcelain else f"{i}: {a['name']} {a['version']}".rstrip())
    elif o.action == "remove":
        remove(o.id)
    elif o.action == "check":
        found = newer(here[o.id])
        print(f"update\t{found[3] if found else 0}" if o.porcelain else f"There is {found[2]}" if found else "This is the newest.")
    elif o.action == "update":
        print("Updated" if update(o.id) else "This is the newest.")
    elif o.action == "info":
        if o.what.removeprefix("appimage-") in here and "/" not in o.what:
            a = here[o.what.removeprefix("appimage-")] | dict(installed=1)
        else:
            path = Path(os.path.abspath(o.what))
            elf, a = peek(path)
            a |= dict(size=path.stat().st_size, installed=1 if a["kind"] == "appimage" and a["id"] in here else "",
                      problem=missing(elf, a["kind"]))
        for k in ("kind", "id", "name", "version", "summary", "icon", "installed", "size", "disk", "source", "problem"):
            print(f"{k}\t{a.get(k, '')}" if o.porcelain else f"{k.capitalize() + ':':12}{a.get(k, '')}")
    else:
        path = Path(os.path.abspath(o.file))
        if o.action == "add":
            print(f"id\t{add(path)}" if o.porcelain else f"Added {add(path)}")
            return
        with open(path, "rb") as f:
            windows = f.read(2) == b"MZ" or path.suffix.lower() in (".msi", ".lnk")
        if windows:
            if not shutil.which("wine"):
                os.execvp("andesite-software", ["andesite-software", "--details", "debian-wine"])
            os.execvp("wine", ["wine", "start", "/unix", str(path), *o.args])
        i = installed_from(path)
        if i:
            os.execv(APPS / i / "run", [str(APPS / i / "run"), *o.args])
        if o.action == "open":
            os.execvp("andesite-software", ["andesite-software", str(path)])
        elf = Elf(path)
        if elf.image:
            i = add(path)
            os.execv(APPS / i / "run", [str(APPS / i / "run"), *o.args])
        os.chmod(path, os.stat(path).st_mode | 0o100)
        os.execv(path, [str(path), *o.args])


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as e:
        sys.exit(f"andesite-appimage: {e}")
