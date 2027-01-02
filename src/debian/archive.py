"""Debian's archive: signed index, catalogue and .deb files. Everything here runs without rights."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from datetime import datetime, timedelta, timezone
from email.parser import BytesHeaderParser
from email.utils import parsedate_to_datetime
import hashlib
import io
import lzma
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import tarfile
import tempfile
import time
from urllib.request import Request, urlopen

from versions import I386, NAME, ONLY64, accepts, compare, dependencies

MAX_FILE = 4 << 30
FORMAT = "3"  # of the catalogue; another number makes it anew


def transfer(url, out, limit):
    """Copies at most `limit` bytes of `url` to a file. Only for what carries its own signature."""
    size = 0
    with urlopen(Request(url, headers={"User-Agent": "quarry-debian/1.0"}), timeout=60) as r:
        if not r.geturl().startswith(("https://", "http://")):
            raise ValueError(f"{url} leads to an unexpected address")
        while block := r.read(1 << 17):
            size += len(block)
            if size > limit:
                raise ValueError(f"{url} is larger than it should be")
            out.write(block)
    out.flush()


def _check(path, size, digest):
    with path.open("rb") as f:
        if os.fstat(f.fileno()).st_size != size or hashlib.file_digest(f, "sha256").hexdigest() != digest:
            raise ValueError(f"{path.name.removesuffix('.part')} does not match its checksum")
    path.rename(path.with_name(path.name.removesuffix(".part")))


def download(files, progress=lambda done: None):
    """Fetches [(url, path, size, SHA-256)] over as few connections as possible. A file gets its
    name only when it is the one that the signed index speaks of."""
    conf, parts = [], []
    for url, path, size, digest in files:
        if not re.fullmatch("[0-9a-f]{64}", digest or "") or not 0 < size <= MAX_FILE or not re.fullmatch(r"https?://[!-~]+", url) or \
                '"' in url or "\\" in url:
            raise ValueError(f"{url}: the index has no usable address or checksum")
        part = path.with_name(path.name + ".part")
        part.unlink(missing_ok=True)
        parts.append((part, size, digest))
        conf.append(f'url = "{url}"\noutput = "{part}"\n')
    if not files:
        return
    argv = ["curl", "--disable", "-fsSL", "--proto", "=https,http", "--retry", "3", "--connect-timeout", "20", "--speed-limit", "100",
            "--speed-time", "60", "--remove-on-error", "--max-filesize", str(max(size for _, _, size, _ in files)), "-Z", "--parallel-max", "8", "-K", "-"]
    with tempfile.TemporaryFile("w+") as stdin:
        stdin.write("".join(conf))
        stdin.seek(0)
        p = subprocess.Popen(argv, stdin=stdin, stderr=subprocess.PIPE, text=True)
        while p.poll() is None:
            time.sleep(0.1)
            progress(sum(part.stat().st_size for part, _, _ in parts if part.exists()))
        error = p.stderr.read().strip()
        p.stderr.close()
    if p.returncode:
        raise OSError(error.splitlines()[0] if error else "the download failed")
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda x: _check(*x), parts))


def signed_text(path, keyring):
    """The part of a clear-signed file that a key of `keyring` vouches for, as gpgv returns it."""
    r = subprocess.run(["gpgv", "--status-fd", "2", "--keyring", str(keyring), "--output", "-", str(path)], capture_output=True)
    states = set(re.findall(rb"^\[GNUPG:\] (\w+)", r.stderr, re.M))
    # Debian signs with the keys of several releases, and a keyring may lack the newest. As in apt,
    # one good signature is enough, and a bad or revoked one is too much.
    if b"GOODSIG" not in states or b"VALIDSIG" not in states or states & {b"BADSIG", b"REVKEYSIG", b"EXPSIG", b"EXPKEYSIG"}:
        raise ValueError("the signature of the package index is not good")
    return r.stdout


def release(text, origin, code, days, now=None):
    """Checks who an index is from and how old it is. Returns {file: (size, SHA-256)}."""
    fields = BytesHeaderParser().parsebytes(text)
    if (fields["Origin"], fields["Codename"]) != (origin, code):
        raise ValueError(f"this is the index of {fields['Origin']} {fields['Codename']}, not of {origin} {code}")
    now = now or datetime.now(timezone.utc)
    date = parsedate_to_datetime(fields["Date"])
    until = parsedate_to_datetime(fields["Valid-Until"]) if fields["Valid-Until"] else date + timedelta(days=days)
    if date > now + timedelta(days=1):
        raise ValueError(f"the index of {origin} {code} is from the future; is the clock right?")
    if until < now:
        raise ValueError(f"the index of {origin} {code} is from {date:%d %B %Y}, which is too old")
    files = {}
    for line in (fields["SHA256"] or "").splitlines():
        part = line.split()
        if len(part) == 3 and re.fullmatch("[0-9a-f]{64}", part[0]) and part[1].isdigit():
            files[part[2]] = int(part[1]), part[0]
    return files


def records(file):
    """The paragraphs of a Packages file, one at a time."""
    rec = {}
    for line in file:
        if line == "\n":
            if rec:
                yield rec
            rec = {}
        elif line[0] not in " \t":
            key, _, value = line.partition(":")
            rec[key] = value.strip()
    if rec:
        yield rec


FIELDS = ("Package", "Version", "Description", "Section", "Source", "Homepage", "Depends", "Pre-Depends", "Replaces", "Installed-Size")


def applications(file):
    """The programs with a window in a DEP-11 file: what the distribution's own software centre shows.

    It is YAML, but always written by the same program and in the same way. These few fields are
    taken out of it line by line, because reading 20 MB with a YAML library takes a minute."""
    def text(v):
        v = v.strip()
        if v in (">", ">-", "|", "|-"):  # it is on the lines below
            return ""
        if len(v) > 1 and v[0] == v[-1] == "'":
            v = v[1:-1].replace("''", "'")
        elif len(v) > 1 and v[0] == v[-1] == '"':
            v = re.sub(r'\\(x[0-9a-fA-F]{2}|u[0-9a-fA-F]{4}|.)', lambda m: chr(int(m[1][1:], 16)) if len(m[1]) > 2 else " " if m[1] in "nt" else m[1], v[1:-1])
        return re.sub(r"[\x00-\x1f\x7f]", " ", v)

    def done():
        if app.get("type") == "desktop-application" and app["package"] and app["name"] and re.fullmatch(NAME, app["package"]):
            return app

    def fresh():
        return dict(type="", package="", id="", name="", summary="", categories=[], icon="", stock="")

    app, key, sub, name, last = fresh(), "", "", "", None
    for line in file:
        line = line.rstrip("\n")
        if line == "---":
            if done():
                yield app
            app, key, last = fresh(), "", None
        elif line[:1] not in (" ", "-", ""):
            key, _, v = line.partition(":")
            sub, last = "", None
            if key in ("Type", "Package"):
                app[key.lower()] = text(v)
        elif key in ("Name", "Summary"):
            if line.startswith("  C: "):
                last = key.lower()
                app[last] = text(line[5:])
            elif last and line.startswith("    "):  # a long one goes on here
                app[last] = f"{app[last]} {text(line)}".strip()
            else:
                last = None
        elif key == "Categories" and line.startswith("- "):
            app["categories"].append(text(line[2:]))
        elif key in ("Launchable", "Icon"):
            if re.fullmatch(r"  [a-z-]+:", line):
                sub = line[2:-1]
            elif key == "Launchable" and sub == "desktop-id" and line.startswith("  - ") and not app["id"]:
                app["id"] = text(line[4:])
            elif key == "Icon" and sub == "cached" and line.startswith("  - name: "):
                name = text(line[10:])
            elif key == "Icon" and sub == "cached" and line == "    width: 64" and re.fullmatch(r"[A-Za-z0-9@+_.-]+\.png", name):
                app["icon"] = app["icon"] or name
            elif key == "Icon" and line.startswith("  stock: "):
                app["stock"] = text(line[9:])
    if done():
        yield app


def unpack_icons(path, dest):
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    with tarfile.open(path, "r|gz") as tar:
        for m in tar:
            name = m.name.removeprefix("./")
            if m.isreg() and m.size < 1 << 18 and re.fullmatch(r"[A-Za-z0-9@+_-][A-Za-z0-9@+_.-]*\.png", name):
                (dest / name).write_bytes(tar.extractfile(m).read())


class Catalogue:
    """What the distribution offers, in one SQLite file."""
    def __init__(self, path, readonly=True):
        self.db = sqlite3.connect(f"file:{path}?mode={'ro' if readonly else 'rwc'}", uri=True)
        self.db.row_factory = sqlite3.Row
        if not readonly:
            self.db.executescript("""
                PRAGMA journal_mode = OFF; PRAGMA synchronous = OFF;
                CREATE TABLE IF NOT EXISTS meta (key PRIMARY KEY, value) WITHOUT ROWID;
                CREATE TABLE IF NOT EXISTS packages (name, version, summary, section, source, homepage, depends, predepends, replaces,
                    installed INTEGER, url, size INTEGER, sha256, origin, part, shared INTEGER);
                CREATE TABLE IF NOT EXISTS provides (name, version, package, pversion, part);
                CREATE TABLE IF NOT EXISTS apps (package, id, name, summary, categories, icon, part);""")

    def meta(self, key):
        row = self.db.execute("SELECT value FROM meta WHERE key = ?", (key,)).fetchone()
        return row and row[0]

    def set_meta(self, key, value):
        self.db.execute("INSERT OR REPLACE INTO meta VALUES (?, ?)", (key, value))

    def has_i386(self):
        return bool(self.db.execute("SELECT 1 FROM meta WHERE key LIKE 'part % i386'").fetchone())

    def has_app(self, name):
        return bool(self.db.execute("SELECT 1 FROM apps WHERE package = ?", (name,)).fetchone())

    def add(self, file, base, origin, part, i386=False):
        prefix = I386 if i386 else ""
        for r in records(file):
            if r.get("Architecture") not in (("i386",) if i386 else ("amd64", "all")):
                continue
            # "shared": it serves programs of every kind, 32-bit ones too
            self.db.execute("INSERT INTO packages VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", (
                prefix + r["Package"], *(r.get(f, "") for f in FIELDS[1:-1]), int(r.get("Installed-Size") or 0) * 1024,
                f"{base}/{r['Filename']}", int(r["Size"]), r["SHA256"], origin, part, r["Architecture"] == "all" or r.get("Multi-Arch") == "foreign"))
            for group in dependencies(r.get("Provides")):
                for name, _, version in group:
                    name = name.removesuffix(ONLY64)
                    self.db.execute("INSERT INTO provides VALUES (?,?,?,?,?)", (prefix + name, version, prefix + r["Package"], r["Version"], part))

    def add_apps(self, file, icons, part):
        for a in applications(file):
            icon = icons / a["icon"] if a["icon"] and (icons / a["icon"]).is_file() else a["stock"]
            self.db.execute("INSERT INTO apps VALUES (?,?,?,?,?,?,?)", (a["package"], a["id"], a["name"], a["summary"], ";".join(a["categories"]), str(icon), part))

    def finish(self):
        self.db.executescript("""
            CREATE INDEX IF NOT EXISTS by_name ON packages (name);
            CREATE INDEX IF NOT EXISTS by_alias ON provides (name);""")
        self.db.commit()

    def get(self, name):
        best = None
        for row in self.db.execute("SELECT * FROM packages WHERE name = ?", (name,)):
            if best is None or compare(row["version"], best["version"]) > 0:
                best = row
        return best

    def providers(self, name, op, wanted):
        for row in self.db.execute("SELECT * FROM provides WHERE name = ? ORDER BY package", (name,)):
            if op and not (row["version"] and accepts(row["version"], op, wanted)):
                continue
            rec = self.get(row["package"])
            if rec and rec["version"] == row["pversion"]:
                yield rec

    def provider(self, name, op, wanted):
        return next(self.providers(name, op, wanted), None)

    def search(self, words, limit=60, exclude=()):
        where = " AND ".join(["(instr(name, ?) OR instr(lower(summary), ?))"] * len(words))
        args = [w.lower() for w in words for _ in "ab"]
        excluded = tuple(exclude)
        if excluded:
            where += " AND name NOT IN (" + ", ".join("?" for _ in excluded) + ")"
            args.extend(excluded)
        rows = self.db.execute(f"SELECT DISTINCT name FROM packages WHERE {where} ORDER BY instr(name, ?) = 0, length(name), name LIMIT ?",
                               (*args, words[0].lower(), limit)).fetchall()
        return [self.get(r[0]) for r in rows]


def refresh(path, name, dist, note=lambda text: None, i386=False):
    """Brings the catalogue up to date. Only the indexes that have changed are read again: the
    large ones change every few months, the one for security updates nearly every day. The 32-bit
    packages are as many again, so they are only in it if something needs them."""
    with tempfile.TemporaryDirectory(dir=path.parent) as t:
        t, now = Path(t), {}
        for base, suite, code, days in dist.sources:
            note(f"Checking {suite}")
            inrelease = t / "InRelease"
            with inrelease.open("wb") as out:
                transfer(f"{base}/dists/{suite}/InRelease", out, 8 << 20)
            files = release(signed_text(inrelease, dist.keyring), dist.origin, code, days)
            for component in dist.components:
                index = f"{component}/binary-amd64/Packages.xz"
                if index not in files:
                    raise ValueError(f"{suite} has no signed index {index}")
                now[f"{suite}/{component}"] = (base, suite, index, *files[index], None)
                index = f"{component}/binary-i386/Packages.xz"
                if i386 and index in files:
                    now[f"{suite}/{component} i386"] = (base, suite, index, *files[index], None)
                apps, icons = f"{component}/dep11/Components-amd64.yml.xz", f"{component}/dep11/icons-64x64.tar.gz"
                if apps in files:
                    now[f"{suite}/{component} programs"] = (base, suite, apps, *files[apps], (icons, *files[icons]) if icons in files else None)
        before = {}
        if path.exists():
            old = Catalogue(path)
            if old.meta("name") == name and old.meta("format") == FORMAT:
                before = {k[5:]: v for k, v in old.db.execute("SELECT key, value FROM meta WHERE key LIKE 'part %'")}
            old.db.close()
        changed = {part: v for part, v in now.items() if before.get(part) != v[4]}
        if not changed and before.keys() == now.keys():
            return
        if before:
            shutil.copyfile(path, t / "new.db")
        new = Catalogue(t / "new.db", readonly=False)
        for part in before.keys() - now.keys() | changed.keys() & before.keys():
            for table in ("packages", "provides", "apps"):
                new.db.execute(f"DELETE FROM {table} WHERE part = ?", (part,))
            new.db.execute("DELETE FROM meta WHERE key = ?", ("part " + part,))
        def fetch(base, suite, file, size, digest):
            out = t / "index"
            try:
                download([(f"{base}/dists/{suite}/{file.rpartition('/')[0]}/by-hash/SHA256/{digest}", out, size, digest)])
            except OSError:
                download([(f"{base}/dists/{suite}/{file}", out, size, digest)])
            return out

        for part, (base, suite, file, size, digest, icons) in changed.items():
            note(f"Reading {part}")
            if not part.endswith(" programs"):
                with lzma.open(fetch(base, suite, file, size, digest), "rt", encoding="utf-8", errors="replace", newline="\n") as f:
                    new.add(f, base, suite, part, part.endswith(" i386"))
            else:
                folder = path.parent.absolute() / "icons" / re.sub(r"[^a-z0-9.-]", "-", part)
                if icons and icons[1]:
                    unpack_icons(fetch(base, suite, *icons), folder)
                with lzma.open(fetch(base, suite, file, size, digest), "rt", encoding="utf-8", errors="replace", newline="\n") as f:
                    new.add_apps(f, folder, part)
            new.set_meta("part " + part, digest)
        for key, value in (("name", name), ("format", FORMAT), ("title", dist.title)):
            new.set_meta(key, value)
        new.finish()
        new.db.close()
        os.chmod(t / "new.db", 0o644)
        (t / "new.db").rename(path)


class _Slice(io.RawIOBase):
    """One member of an ar archive."""
    def __init__(self, file, size):
        self.file, self.left = file, size

    def readable(self):
        return True

    def readinto(self, b):
        data = self.file.read(min(len(b), self.left))
        b[:len(data)] = data
        self.left -= len(data)
        return len(data)


@contextmanager
def member(deb, wanted):
    """The unpacked tar archive `wanted` ("data" or "control") of a .deb, as a stream."""
    with open(deb, "rb") as file:
        if file.read(8) != b"!<arch>\n":
            raise ValueError(f"{deb} is not a Debian package")
        while len(head := file.read(60)) == 60 and head[58:] == b"`\n":
            name, size = head[:16].rstrip(b" /").decode("ascii", "replace"), int(head[48:58])
            if not name.startswith(wanted + ".tar"):
                file.seek(size + size % 2, 1)
                continue
            part = io.BufferedReader(_Slice(file, size), 1 << 16)
            kind = name.removeprefix(wanted + ".tar")
            if kind in ("", ".xz", ".gz"):
                import gzip
                yield {"": lambda f: f, ".xz": lzma.open, ".gz": gzip.open}[kind](part)
                return
            if kind == ".zst":
                with tempfile.TemporaryFile() as packed:
                    shutil.copyfileobj(part, packed)
                    packed.seek(0)
                    p = subprocess.Popen(["zstd", "-dcq"], stdin=packed, stdout=subprocess.PIPE)
                    try:
                        yield p.stdout
                    finally:
                        p.stdout.close()
                        if p.wait() not in (0, 1, -13):
                            raise ValueError(f"{deb} is damaged")
                return
            raise ValueError(f"{deb}: unknown compression {kind}")
    raise ValueError(f"{deb} has no {wanted} archive")
