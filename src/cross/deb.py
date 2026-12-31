"""Read signed APT archives and unpack only the payload of a binary package."""
from contextlib import contextmanager
from datetime import datetime, timedelta, timezone
from email.parser import BytesHeaderParser
from email.utils import parsedate_to_datetime
import hashlib
import lzma
from pathlib import Path
import re
import sqlite3
import subprocess
import tarfile
import tempfile
from urllib.request import Request, urlopen

INDEX = "main/binary-amd64/Packages.xz"
NAME = r"[a-z0-9][a-z0-9+.-]*"
BLOCKED = {"systemd", "systemd-sysv", "init", "dbus-daemon", "udev", "systemd-userdbd",
           "dbus", "dbus-user-session", "dbus-x11"}
SESSION = {"default-dbus-session-bus", "dbus-session-bus"}


def _transfer(url, path, size):
    if not url.startswith("https://") or size <= 0 or size > 2**31:
        raise ValueError("Invalid archive location or size")
    h = hashlib.sha256()
    request = Request(url, headers={
        "User-Agent": "Andesite-Cross/1.0 (+https://github.com/metecode67/andesite-linux)"})
    with urlopen(request, timeout=45) as response, path.open("wb") as out:
        if not response.geturl().startswith("https://"):
            raise ValueError("Insecure redirect")
        while block := response.read(131072):
            size -= len(block)
            if size < 0:
                raise ValueError("Archive exceeds declared length")
            out.write(block)
            h.update(block)
    return size, h.hexdigest()


def download(url, path, size, digest):
    if not digest or not re.fullmatch("[0-9a-f]{64}", digest):
        raise ValueError("Missing or invalid archive SHA-256")
    if _transfer(url, path, size) != (0, digest):
        raise ValueError(f"Package size or SHA-256 mismatch for {url}")


# Bootstrap pins from the authenticated trixie main/amd64 index. Fetch only
# during catalogue use. Neither a verifier nor a trust store is installed as root.
VERIFIER = ("g/gnupg2/gpgv-static_2.4.7-21+deb13u1+b5_amd64.deb", 1202324,
            "cf12335ce3a8c6994a2008cd04cdf4d8e1e84a6d2e1aa9c78e3a6d4c235c2911",
            "./usr/bin/gpgv-static")


def bootstrap(work, item):
    filename, size, digest, member = item
    package = work / "bootstrap.deb"
    download("https://deb.debian.org/debian/pool/main/" + filename, package, size, digest)
    dest = work / Path(member).name
    with data_member(package) as stream, tarfile.open(fileobj=stream, mode="r|*") as archive:
        for entry in archive:
            if entry.name == member and entry.isfile():
                dest.write_bytes(archive.extractfile(entry).read())
                if item == VERIFIER:
                    dest.chmod(0o700)
                return dest
    raise ValueError(f"Missing archive component {member}")


def check_release(path, keys, origin, code, suite, days):
    # Parse only authenticated output. Never split a cleartext signature ourselves.
    verified = path.with_suffix(".verified")
    status = subprocess.run([Path(keys).parent / "gpgv-static", "--keyring", keys, "--status-fd=1",
                             "--output", verified, path], check=True,
                            stdout=subprocess.PIPE).stdout
    if (not any(line.startswith(b"[GNUPG:] VALIDSIG ") for line in status.splitlines())
            or re.search(rb"\[GNUPG:\] (?:EXPKEYSIG|EXPSIG|REVKEYSIG|BADSIG|ERRSIG|NO_PUBKEY) ", status)):
        raise ValueError("No valid archive signature")
    with verified.open("rb") as file:
        fields = BytesHeaderParser().parse(file)
    if (fields["Origin"], fields["Codename"], fields["Suite"]) != (origin, code, suite):
        raise ValueError(f"Wrong release for {origin} {suite}")
    now = datetime.now(timezone.utc)
    date = parsedate_to_datetime(fields["Date"])
    if (date > now + timedelta(minutes=10) or date + timedelta(days=days) < now
            or ("Valid-Until" in fields and parsedate_to_datetime(fields["Valid-Until"]) <= now)):
        raise ValueError(f"Stale or future release for {suite}")
    for line in fields["SHA256"].splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[2] == INDEX and re.fullmatch("[a-f0-9]{64}", fields[0]):
            return int(fields[1]), fields[0]
    raise ValueError("Missing signed amd64 index")


@contextmanager
def data_member(path):
    with path.open("rb") as file:
        if file.read(8) != b"!<arch>\n":
            raise ValueError("Invalid deb archive")
        while header := file.read(60):
            if len(header) != 60 or header[58:] != b"\x60\n":
                raise ValueError("Malformed deb header")
            name = header[:16].rstrip(b" /")
            size = int(header[48:58])
            if size < 0 or file.tell() + size > path.stat().st_size:
                raise ValueError("Invalid member length")
            if name in (b"data.tar", b"data.tar.gz", b"data.tar.xz", b"data.tar.zst"):
                yield file
                return
            file.seek(size + size % 2, 1)
    raise ValueError("Missing deb payload")


def compare(a, b):
    def split(version):
        epoch, _, rest = version.partition(":")
        upstream, dash, revision = (rest or version).rpartition("-")
        return int(epoch if rest else 0), upstream if dash else revision, revision if dash else "0"

    def order(c):
        if c == "~":
            return -1
        if not c or c.isdigit():
            return 0
        return ord(c) + (0 if c.isalpha() else 256)

    def part(x, y):
        while x or y:
            while (x and not x[0].isdigit()) or (y and not y[0].isdigit()):
                diff = order(x[:1]) - order(y[:1])
                if diff:
                    return diff
                x, y = x[1:], y[1:]
            i, j = re.match(r"\d*", x)[0], re.match(r"\d*", y)[0]
            diff = int(i or 0) - int(j or 0)
            if diff:
                return diff
            x, y = x[len(i):], y[len(j):]
        return 0

    e, u, r = split(a)
    f, v, s = split(b)
    return e - f or part(u, v) or part(r, s)


def accepts(version, op, required):
    if not op:
        return True
    sign = compare(version, required)
    return {"=": sign == 0, ">>": sign > 0, "<<": sign < 0,
            ">=": sign >= 0, "<=": sign <= 0}[op]


def resolve(index, requested):
    chosen = {}
    queue = list(requested)
    alternatives = []
    while queue or alternatives:
        group = queue.pop() if queue else alternatives.pop()
        # A required dependency can also satisfy a later alternative (e.g.
        # LibreOffice's graphical core versus the conflicting headless core).
        def priority(choice):
            match = re.match(NAME, choice.strip())
            return not match or match[0] not in chosen

        for choice in sorted(group.split("|"), key=priority):
            match = re.fullmatch(rf"({NAME})(?::(?:any|native|amd64))?"
                                 r"(?:\s*\((>=|<=|=|<<|>>)\s*([^)]+)\))?", choice.strip())
            if not match:
                raise ValueError(f"Unsupported dependency {choice}")
            name, op, version = match.groups()
            if name in SESSION and not op and name not in requested:
                break  # The desktop already supplies the shared session bus.
            if name in BLOCKED:
                continue
            rec = index.get(name)
            if rec and accepts(rec["Version"], op, version):
                break
            if hasattr(index, "provider"):
                provider = index.provider(name, op, version)
                if provider:
                    name, rec = provider
                    break
        else:
            raise ValueError(f"Unavailable or service dependency {group}")
        if name in SESSION or name in chosen:
            continue
        chosen[name] = rec
        for key in ("Pre-Depends", "Depends"):
            for dep in rec.get(key, "").split(","):
                if dep.strip():
                    (alternatives if "|" in dep else queue).append(dep.strip())
    return chosen


def records(path, cancelled):
    # Keep the full catalogue on temporary disk. Only one paragraph is live.
    with lzma.open(path, "rt", encoding="utf-8", errors="replace") as file:
        rec = {}
        for line in file:
            if line == "\n":
                if cancelled():
                    raise InterruptedError("Catalogue closed")
                if rec.get("Architecture") in ("all", "amd64"):
                    yield rec
                rec = {}
            elif not line.startswith(" "):
                key, _, value = line.partition(": ")
                rec[key] = value.strip()


class Catalogue:
    def __init__(self, work, adapter, cancelled=lambda: False):
        work = work.resolve()
        bootstrap(work, VERIFIER)
        keys = bootstrap(work, adapter.KEYS)
        self.db = sqlite3.connect(work / "packages.db")
        self.db.row_factory = sqlite3.Row
        self.db.execute("""CREATE TABLE packages (Package, Version, Description,
                        Depends, "Pre-Depends", URL, Size, SHA256, Provides)""")
        self.db.execute("CREATE TABLE providers (name, package, version, provided)")
        for base, suite, code, days in adapter.SOURCES:
            if cancelled():
                raise InterruptedError("Catalogue closed")
            source = f"{base}/dists/{code if suite.startswith('stable') else suite}"
            with tempfile.TemporaryDirectory(dir=work) as folder:
                release = Path(folder) / "InRelease"
                # Only InRelease is authenticated directly by gpgv instead of a parent digest.
                _transfer(source + "/InRelease", release, 4 * 1024 * 1024)
                size, digest = check_release(release, keys, adapter.ORIGIN,
                                             code, suite, days)
                if cancelled():
                    raise InterruptedError("Catalogue closed")
                path = Path(folder) / "Packages.xz"
                download(source + "/" + INDEX, path, size, digest)
                self.db.executemany("INSERT INTO packages VALUES (?,?,?,?,?,?,?,?,?)", (
                    (r["Package"], r["Version"], r.get("Description", ""),
                     r.get("Depends", ""), r.get("Pre-Depends", ""),
                     base + "/" + r["Filename"], int(r["Size"]), r["SHA256"], r.get("Provides", ""))
                    for r in records(path, cancelled)))
        for package, version, provides in self.db.execute(
                "SELECT Package, Version, Provides FROM packages WHERE Provides != ''"):
            for alias in provides.split(","):
                match = re.fullmatch(rf"({NAME})(?:\s+\(=\s*([^)]+)\))?", alias.strip())
                if match:
                    self.db.execute("INSERT INTO providers VALUES (?,?,?,?)",
                                    (match[1], package, version, match[2]))
        self.db.execute("CREATE INDEX aliases ON providers(name)")
        self.db.execute("CREATE INDEX names ON packages(Package)")
        self.db.commit()

    def get(self, name):
        best = None
        for row in self.db.execute("SELECT * FROM packages WHERE Package=?", (name,)):
            if not best or compare(row["Version"], best["Version"]) > 0:
                best = dict(row)
        return best

    def provider(self, name, op, required):
        for package, version, provided in self.db.execute(
                "SELECT package, version, provided FROM providers WHERE name=? ORDER BY package", (name,)):
            if package in BLOCKED or (op and not provided):
                continue
            rec = self.get(package)
            if rec["Version"] == version and accepts(provided, op, required):
                return package, rec
        return None

    def search(self, term):
        return [self.get(row[0]) for row in self.db.execute(
            "SELECT DISTINCT Package FROM packages WHERE instr(Package, ?) "
            "ORDER BY length(Package), Package LIMIT 40", (term.lower(),))]
