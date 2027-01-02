"""Makes a Quarry package out of a .deb.

The files keep their places, because programs have those built in. Debian's libraries live in
/usr/lib/x86_64-linux-gnu, where Andesite has nothing. A file that belongs to an Andesite package
is left out: Andesite's stays. So are install scripts, raised rights, and everything in
directories from which the system itself takes orders. quarry checks the result again and refuses
a package that breaks these rules (src/quarry/foreign.c)."""
import hashlib
import io
import os
import posixpath
import re
import shlex
import subprocess
import tarfile
import tempfile

from archive import I386, member
from versions import for_quarry

LIBS, LIBS32 = "usr/lib/x86_64-linux-gnu", "usr/lib/i386-linux-gnu"
PLACES = ("usr/", "etc/", "opt/")
MERGED = (("bin/", "usr/bin/"), ("sbin/", "usr/bin/"), ("lib/", "usr/lib/"), ("lib64/", "usr/lib/"),
          ("usr/sbin/", "usr/bin/"), ("usr/games/", "usr/bin/"), ("usr/lib64/", "usr/lib/"), ("var/lib/tex-common/", "usr/share/tex-common/parts/"),
          ("var/lib/ghc/", "usr/lib/ghc/lib/"))
# The same places as in foreign.c, and a few that are of no use here. tests/debian compares the two.
DROP = re.compile(r"""(
    etc/(andesite|apparmor|apt|audit|bash|binfmt\.d|cron|crypttab|dbus-1|default|dinit\.d|doas|dpkg|environment|fstab|group|gshadow|host|init|iwd|ld|
        login|logrotate|mkinitramfs|modprobe\.d|modules|network|nftables|nsswitch|pam|passwd|polkit-1|profile|quarry|rc|resolv|security|
        shadow|shells|skel|ssh|ssl/|sub|sudo|sysctl|syslog|systemd|tmpfiles\.d|udev|xdg/autostart|X11/X|zsh) |
    usr/lib/(andesite|binfmt\.d|dinit\.d|environment\.d|firmware|init|ld-musl|modprobe\.d|modules|pam|quarry|security|sysctl\.d|
        systemd|sysusers\.d|tmpfiles\.d|udev|debug/|python[^/]*(\.zip|/site-packages/)) |
    usr/local | usr/share/(andesite|apport|bash-completion/bash_completion|bug/|dbus-1/system|doc-base/|info/|initramfs-tools|lintian/|menu/|
        mkinitramfs|polkit-1|quarry|wayland-sessions|xsessions) |
    usr/share/doc/[^/]+/(?!copyright$) )""", re.X)
PYTHON = re.compile(rb"#!\s*(?:/usr/bin/env\s+python3|/usr/bin/python3)(?=\s)")
PERL = re.compile(rb"#!\s*(?:/usr/bin/env\s+perl|/usr/bin/perl)(?=\s)")
# glibc's loader ends its search in /lib and /usr/lib. Those hold musl's libraries here, and one
# of them in a glibc program would bring it down. Names of the same length that do not exist:
SEARCH, NOWHERE = b"/lib/\0/usr/lib/\0", b"/-no/\0/-no/-no/\0"


def place(name, libs=LIBS):
    """Where a file goes: the merged directories of Andesite, without a leading slash."""
    path = posixpath.normpath(name.lstrip("/") if name.startswith("/") else name)
    if path == ".":
        return ""
    if path.startswith("..") or "\n" in path or "\t" in path:
        raise ValueError(f"unsafe path {name!r}")
    for old, new in MERGED:
        if path.startswith(old):
            path = new + path[len(old):]
            break
    if re.fullmatch(r"usr/lib/lib[^/]*\.so[^/]*", path):  # musl's loader looks there
        path = f"{libs}/{path[8:]}"
    return path


def links(script):
    """What a postinst does with update-alternatives, ln -s and ucf, as far as it is written out:
    (link, target) pairs, and (copy, original) pairs. Fixed variables and loops over fixed words
    count as written out. The script itself never runs."""
    made, copies, fixed, loops = [], [], {}, {}

    def fill(text, values):
        return re.sub(r"\$(?:\{(\w+)\}|(\w+))", lambda m: values.get(m[1] or m[2], m[0]), text)

    for line in script.replace("\\\n", " ").splitlines():
        if m := re.fullmatch(r"\s*(\w+)=(?:'([^'$`]*)'|\"([^\"`]*)\"|([^\s'\"`;]*))\s*;?", line):
            value = fill(m[2] or m[3] or m[4] or "", fixed)
            fixed.pop(m[1], None)
            if "$(" not in value:
                fixed[m[1]] = value
        elif m := re.match(r"\s*for\s+(\w+)\s+in\s+([^;]*)", line):
            words = fill(m[2], fixed).replace('"', "").split()
            loops.pop(m[1], None)
            if len(words) < 100 and not re.search(r"[$`*'(]", " ".join(words)):
                loops[m[1]] = words
        if "update-alternatives" not in line and not re.match(r"\s*(ln|ucf)\s", line):
            continue
        line = fill(line, fixed)
        lines = [line]
        for name, words in loops.items():
            if re.search(rf"\$(\{{{name}\}}|{name}\b)", line):
                lines = [fill(x, {name: w}) for x in lines for w in words][:1000]
        for line in lines:
            try:
                words = shlex.split(line.strip().rstrip(";"), comments=True)
            except ValueError:
                continue
            whole = lambda *names: all(n[:1] == "/" and not re.search(r"[$`*]", n) for n in names)
            if words[:1] == ["ucf"]:
                if len(words) > 2 and whole(*words[-2:]):
                    copies.append((words[-1], words[-2]))
                continue
            if words[:1] == ["ln"]:
                flags, rest = "".join(w for w in words[1:] if w[:1] == "-"), [w for w in words[1:] if w[:1] != "-"]
                if len(rest) == 2 and "s" in flags and re.fullmatch("[-sfnTv]+", flags):
                    words = ["--slave", rest[1], "", rest[0]]
            for i, w in enumerate(words):
                if w in ("--install", "--slave") and len(words) > i + 3 and whole(words[i + 1], words[i + 3]):
                    made.append((words[i + 1], words[i + 3]))
    return made, copies


def desktop_keys(text):
    keys, section = {}, ""
    for line in text.decode("utf-8", "replace").splitlines():
        if line.startswith("["):
            section = line.strip()
        elif section == "[Desktop Entry]" and "=" in line and not line.startswith("#"):
            k, _, v = line.partition("=")
            keys.setdefault(k.strip(), re.sub(r"[\x00-\x1f\x7f]", " ", v.strip()))
    return keys


def starts_through_pkexec(text):
    """Whether this menu entry runs through pkexec, which Andesite does not have."""
    keys = desktop_keys(text)
    if posixpath.basename(keys.get("TryExec", "").strip()) == "pkexec":
        return True
    try:
        words = shlex.split(keys.get("Exec", ""))
    except ValueError:
        words = keys.get("Exec", "").split()
    while words and posixpath.basename(words[0]) == "env":
        words = words[1:]
        while words and "=" in words[0]:
            words = words[1:]
    return bool(words) and posixpath.basename(words[0]) == "pkexec"


def application(name, text):
    """A line for Software, as tools/lib/andesite.py makes it for Andesite's own packages."""
    if starts_through_pkexec(text):
        return None
    keys = desktop_keys(text)
    if keys.get("Type") != "Application" or "true" in (keys.get("NoDisplay"), keys.get("Hidden")) or not keys.get("Name"):
        return None
    return "\t".join([name, keys["Name"], keys.get("Comment", ""), keys.get("Categories", "").strip(";"), keys.get("Icon", "")])


class System:
    """What is on this computer already."""
    def __init__(self, root="/", prefix="debian", python=None, perl=None):
        self.root, self.prefix, self.python, self.perl = root, prefix, python, perl
        self.native, self.commands, self.foreign = {}, {}, {}
        self.reals = {}  # directory -> where links on the disk take it

    def real(self, path):
        return os.path.join(self.root, path)


def unpack(deb, system, work, libs=LIBS):
    """Reads a .deb. Returns its files as {path: (kind, mode, (offset, size, sha256), target)}, its
    menu entries, and a temporary file with the contents. Several can run at once."""
    entries, app, state = {}, [], {}
    blob = tempfile.TemporaryFile(dir=work)
    origin = {}  # path in the .deb -> (offset, size, sha256), for hard links

    def store(source, first=b""):
        h, at, size = hashlib.sha256(first), blob.tell(), len(first)
        blob.write(first)
        while block := source.read(1 << 18):
            h.update(block)
            blob.write(block)
            size += len(block)
        return at, size, h.hexdigest()

    with member(deb, "data") as stream, tarfile.open(fileobj=stream, mode="r|") as tar:
        for m in tar:
            raw, path = posixpath.normpath(m.name), place(m.name, libs)
            if path.startswith("var/lib/") and m.isreg() and m.size < 1 << 22:
                state["/" + path] = "f", 0o644, store(tar.extractfile(m)), None
            if not path.startswith(PLACES) or DROP.match(path):
                continue
            if m.isdir():
                continue  # quarry removes empty ones; the files below bring their own
            if m.issym():
                target = m.linkname
                if path.startswith(libs) and raw.startswith("./usr/lib/lib") or "\n" in target or "\t" in target:
                    target = "/" + place(posixpath.join(posixpath.dirname(raw), target), libs)
                resolved = posixpath.normpath(target if target.startswith("/") else posixpath.join("/" + posixpath.dirname(raw), target))
                for old, new in MERGED:
                    if not old.startswith("var/"):
                        continue
                    base = "/" + old.rstrip("/")
                    if resolved == base or resolved.startswith(base + "/"):
                        moved = "/" + new.rstrip("/") + resolved[len(base):]
                        if moved == "/" + path:
                            target = None  # the moved files make this a real directory
                        else:
                            target = moved
                        break
                if target is not None:
                    entries[path] = ("l", 0o777, None, target)
                continue
            mode = m.mode & 0o755
            if m.islnk():
                data = origin.get(posixpath.normpath(m.linkname))
                if data is None:
                    raise ValueError(f"{deb}: /{path} is a link to a file that is not there")
            elif m.isreg():
                file, first = tar.extractfile(m), b""
                if m.size < 1 << 22 and path.endswith(("/ld-linux-x86-64.so.2", "/ld-linux.so.2")):
                    first = file.read()
                    if SEARCH not in first:
                        raise ValueError("this glibc looks for libraries in another way than expected")
                    first = first.replace(SEARCH, NOWHERE)
                elif path.startswith("usr/share/applications/") and path.endswith(".desktop") and m.size < 1 << 18:
                    first = file.read()
                    if starts_through_pkexec(first):
                        continue  # no pkexec here; the normal entry still opens the program
                    line = application(path[23:], first) if "/" not in path[23:] else None
                    if line:
                        app.append((path, line))
                elif m.size < 1 << 22 and mode & 0o111:
                    first = file.read(256)
                    if system.python:
                        first = PYTHON.sub(b"#!/usr/bin/" + system.python.encode(), first, count=1)
                    if system.perl:
                        first = PERL.sub(b"#!/usr/bin/" + system.perl.encode(), first, count=1)
                data = store(file, first)
            else:
                continue  # a device or a pipe
            origin[raw] = data
            entries[path] = ("f", mode, data, None)
            # Wine's install script makes its own copy of this library, marked as belonging to it
            if m := re.fullmatch(r"usr/(i686|x86_64)-w64-mingw32/lib/(zlib[^/]*\.dll)", path):
                blob.seek(data[0])
                dll = blob.read(data[1])
                blob.seek(0, os.SEEK_END)
                dll = store(io.BytesIO(dll[:64] + b"Wine builtin DLL" + bytes(16) + dll[96:]))
                for where in (LIBS, LIBS32):
                    entries[f"{where}/wine/{m[1].replace('i686', 'i386')}-windows/{m[2]}"] = ("f", 0o644, dll, None)
            # LibreOffice's install script copies these where its own links point to
            if path.startswith("usr/lib/libreoffice/share/.registry/"):
                entries["etc/libreoffice/registry/" + posixpath.basename(path)] = ("f", 0o644, data, None)

    if any(p.endswith("/chrome_100_percent.pak") for p in entries):  # Electron
        for path, _ in app:
            at, size, _ = entries[path][2]
            blob.seek(at)
            text = re.sub(rb"(?m)^(Exec *= *)(?=\S)", rb"\1andesite-electron ", blob.read(size))
            blob.seek(0, os.SEEK_END)
            entries[path] = ("f", 0o644, store(io.BytesIO(text)), None)

    for path, e in entries.items():  # data that the package keeps in /var, where only links would lead to it
        if e[0] == "l":
            entries[path] = state.get(posixpath.normpath(posixpath.join("/", posixpath.dirname(path), e[3])), e)

    with member(deb, "control") as stream, tarfile.open(fileobj=stream, mode="r|") as tar:
        for m in tar:
            if posixpath.normpath(m.name) == "postinst" and m.isreg() and m.size < 1 << 20:
                made, copies = links(tar.extractfile(m).read().decode("utf-8", "replace"))
                for copy, original in copies:  # settings that the script puts into /etc
                    if place(copy).startswith("etc/") and not DROP.match(place(copy)) and place(original) in entries:
                        entries.setdefault(place(copy), entries[place(original)])
                for link, target in made:
                    path = place(link)
                    if path.startswith(PLACES) and not DROP.match(path) and place(target) in entries:
                        entries.setdefault(path, ("l", 0o777, None, "/" + place(target)))
    for path in list(entries):
        if m := re.fullmatch(r"usr/bin/([^/]+)-stable", path):  # Wine's commands: a tool of Debian's makes the usual names
            entries.setdefault("usr/bin/" + m[1], ("l", 0o777, None, m[1] + "-stable"))
        elif m := re.fullmatch(r"usr/share/games/([^/]+)/.*", path):  # SuperTux looks from /usr/bin/share/games/...
            entries.setdefault("usr/bin/share/games/" + m[1], ("l", 0o777, None, "/usr/share/games/" + m[1]))
        elif m := re.fullmatch(r"(usr/lib(?:exec)?/gcc/([^/]+)/[^/]+/)collect2", path):  # before /usr/bin, where Andesite's own may be
            for tool in ("as", "ld"):
                entries.setdefault(m[1] + tool, ("l", 0o777, None, f"/usr/bin/{m[2]}-{tool}"))
        elif (m := re.fullmatch(r"(etc/php/[^/]+/)mods-available/([^/]+\.ini)", path)) and entries[path][0] == "f":
            blob.seek(entries[path][2][0])
            order = re.search(rb"^; *priority *= *(\d\d)", blob.read(min(entries[path][2][1], 4096)), re.M)
            entries.setdefault(f"{m[1]}cli/conf.d/{order[1].decode() if order else 20}-{m[2]}", ("l", 0o777, None, "/" + path))
    return _through_links(entries), app, blob


def settle(unpacked, rec, native, system):
    """Leaves out what Andesite or another package has. Returns the native packages that are needed
    for the commands that were left out. One package after the other, because the first one wins."""
    entries, name, natives = unpacked[0], f"{system.prefix}-{rec['name']}", set(native)
    for path in list(entries):
        owner = system.native.get(path) or (system.commands.get(path[8:]) if path.startswith("usr/bin/") else None)
        other = system.foreign.get(path)
        if owner and path.startswith("usr/bin/"):
            natives.add(owner)
        if owner or (other and other != name) or _in_the_way(system, path) or _closed(system, path):
            entry = entries.pop(path)
            # A header for glibc instead of the one for musl: Debian's compilers look into this directory first
            own = path.replace("usr/include/", f"usr/include/{LIBS32[8:] if rec['name'].startswith(I386) else LIBS[8:]}/", 1)
            if owner and path.startswith("usr/include/") and entry[0] == "f" and not (
                    own in entries or own in system.native or own in system.foreign or _in_the_way(system, own) or _closed(system, own)):
                entries[own] = entry
    for path in entries:
        system.foreign[path] = name
    return sorted(natives)


def _through_links(entries):
    """A package may put files below one of its own links to a directory. Quarry wants the real path."""
    out = {}
    for path, e in entries.items():
        for _ in range(10):
            parts = path.split("/")
            for i in range(1, len(parts)):
                up = entries.get("/".join(parts[:i]))
                if up:
                    if up[0] != "l":
                        raise ValueError(f"/{path} lies below a file")
                    path = place(posixpath.join("/", "/".join(parts[:i - 1]), up[3], *parts[i:]))
                    break
            else:
                break
        else:
            raise ValueError(f"/{path} lies below links that go round in circles")
        out.setdefault(path, e)
    return out


def _closed(system, path):
    """Whether links on the disk lead from there to a place that is closed: quarry would refuse the package."""
    up, last = posixpath.split(path)
    if up not in system.reals:
        system.reals[up] = os.path.relpath(os.path.realpath(system.real(up)), os.path.realpath(system.root))
    real = system.reals[up]
    return real != up and (not f"{real}/".startswith(PLACES) or bool(DROP.match(f"{real}/{last}")))


def _in_the_way(system, path):
    """Whether the disk has a directory where the package has a file, or the other way round."""
    if os.path.isdir(system.real(path)):
        return True
    up = posixpath.dirname(path)
    while up:
        if os.path.lexists(system.real(up)):
            return not os.path.isdir(system.real(up))
        up = posixpath.dirname(up)
    return False


def write(unpacked, rec, needs, natives, prefix, out_dir):
    """Writes the package to out_dir and returns its block for the index."""
    entries, app, blob = unpacked
    name, apps = f"{prefix}-{rec['name']}", [x for p, x in app if p in entries]
    dirs = {""}
    for path in entries:
        while (path := posixpath.dirname(path)) not in dirs:
            dirs.add(path)
    dirs.remove("")
    everything = sorted([(d, ("d", 0o755, None, None)) for d in dirs] + list(entries.items()))
    manifest, size = [], 0
    for path, (kind, mode, data, target) in everything:
        manifest.append(f"{kind}\t{mode:04o}\t{data[1] if data else 0}\t{data[2] if data else '-'}\t{path}" + (f"\t{target}" if target else ""))
        size += data[1] if data else 0
    clean = lambda s: re.sub(r"[\x00-\x1f\x7f]", " ", s or "")
    version = for_quarry(rec["version"])
    info = [("name", name), ("version", version), ("arch", "x86_64"), ("base", f"{prefix}-{(rec['source'] or rec['name']).split(' ')[0]}"),
            ("summary", clean(rec["summary"])), ("url", clean(rec["homepage"])), ("license", f"see /usr/share/doc/{rec['name'].removeprefix(I386)}/copyright"),
            ("size", size), ("origin", rec["origin"]), ("debversion", rec["version"]), ("debsha256", rec["sha256"])]
    info += [("depend", f"{prefix}-{n}>={for_quarry(r)}") for n, r in needs] + [("depend", n) for n in natives]
    info += [("conffile", "/" + p) for p, e in sorted(entries.items()) if p.startswith("etc/") and e[0] == "f"]
    info += [("command", p[8:]) for p in sorted(entries) if re.fullmatch(r"usr/bin/[^/]+", p)]
    info += [("app", a) for a in apps]
    text = "".join(f"{k} = {v}\n" for k, v in info)
    file = re.sub(r"[^A-Za-z0-9._-]", "_", f"{name}-{version}.x86_64.qpk")
    path = os.path.join(out_dir, file)
    with open(path, "wb") as out:
        z = subprocess.Popen(["zstd", "-q", "-1", "-c"], stdin=subprocess.PIPE, stdout=out)
        with tarfile.open(fileobj=z.stdin, mode="w|", format=tarfile.GNU_FORMAT, bufsize=1 << 18) as tar:
            def put(name, kind, mode, size=0, link="", source=None):
                ti = tarfile.TarInfo(name)
                ti.type, ti.mode, ti.size, ti.linkname = kind, mode, size, link
                tar.addfile(ti, source)
            for n, t in ((".PKGINFO", text), (".FILES", "".join(x + "\n" for x in manifest))):
                put(n, tarfile.REGTYPE, 0o644, len(t.encode()), source=io.BytesIO(t.encode()))
            for p, (kind, mode, data, target) in everything:
                if kind == "f":
                    blob.seek(data[0])
                    put(p, tarfile.REGTYPE, mode, data[1], source=blob)
                else:
                    put(p, tarfile.DIRTYPE if kind == "d" else tarfile.SYMTYPE, mode, link=target or "")
        z.stdin.close()
        if z.wait():
            raise OSError("zstd could not write the package; is the disk full?")
    with open(path, "rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    return f"{text}file = {file}\ncsize = {os.path.getsize(path)}\nsha256 = {digest}\n"
