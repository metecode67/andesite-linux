"""The part that talks to the network and reads foreign packages. It runs as the user
quarry-debian, which owns nothing but its working directory. helper.py starts it."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import time

from archive import FIELDS, I386, Catalogue, download, member, records, refresh
from convert import LIBS, LIBS32, System, settle, unpack, write
import distributions
from resolve import RUNTIME, WIDE, Unavailable, resolve
from versions import NAME, accepts, compare, for_quarry, provides

INSTALLED, INDEXES, REPO = Path("var/lib/quarry/installed"), Path("var/lib/quarry/repos"), Path("var/lib/quarry-debian/repo")
CATALOGUE, DEBS, OUT = Path("catalogue.db"), Path("debs"), Path("out")
RUNTIMES = {"runtime": "", "runtime32": I386}  # packages of our own, and the kind of package that they bring
PORCELAIN = bool(os.environ.get("QUARRY_PORCELAIN"))


_said = None


def say(text, percent=-1.0):
    global _said
    if PORCELAIN:
        print(f"progress\t{percent:.1f}\t1\t{text}", flush=True)
    elif text != _said:
        print(f":: {text}", flush=True)
    _said = text


def languages(root):
    """The languages set on this system for which glibc needs a file of its own."""
    try:
        text = (root / "etc/locale.conf").read_text()
    except OSError:
        return set()
    return set(re.findall(r"^(?:LANG|LC_[A-Z]+)=[\"']?([a-z]{2,3}_[A-Z]{2}(?:@[a-z]+)?)\.(?:UTF-8|utf8)", text, re.M))


def fields(text):
    out = {}
    for line in text.splitlines():
        k, sep, v = line.partition(" = ")
        if sep:
            out.setdefault(k, []).append(v)
    return out


def local(path):
    """What the catalogue would say about a .deb that somebody downloaded."""
    with member(path, "control") as stream, tarfile.open(fileobj=stream, mode="r|") as tar:
        for m in tar:
            if m.name in ("control", "./control") and m.size < 1 << 20:
                r = next(records(tar.extractfile(m).read().decode("utf-8", "replace").splitlines(keepends=True)))
                break
        else:
            raise ValueError("this is not a Debian package")
    if r.get("Architecture") not in ("amd64", "all", "i386"):
        raise Unavailable(f"this package is for {r.get('Architecture')} computers")
    if not re.fullmatch(NAME, r.get("Package", "")) or not r.get("Version"):
        raise ValueError("this is not a Debian package")
    with open(path, "rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    rec = {k.lower().replace("-", ""): r.get(k, "") for k in FIELDS[1:]}
    kind = I386 if r["Architecture"] == "i386" else ""
    return rec | dict(name=kind + r["Package"], shared=r["Architecture"] == "all" or r.get("Multi-Arch") == "foreign",
                      summary=r.get("Description", ""), url=path, size=os.path.getsize(path), sha256=digest, origin="file",
                      installed=int(rec["installedsize"] or 0) * 1024, provides=[(kind + n, v) for n, v in provides(r.get("Provides"))])


class With:
    """A catalogue with a few packages from files in front of it."""
    def __init__(self, catalogue, files):
        self.files, self.catalogue = files, catalogue
        self.has_app, self.has_i386 = catalogue.has_app, catalogue.has_i386

    def get(self, name):
        return self.files.get(name) or self.catalogue.get(name)

    def provider(self, name, op, wanted):
        # All these local files were explicitly requested. Use the aliases
        # of the actual selected record, not those of a superseded catalogue
        # package of the same name.
        for rec in self.files.values():
            for alias, version in rec["provides"]:
                if alias == name and (not op or (version is not None and accepts(version, op, wanted))):
                    return rec
        return next((rec for rec in self.catalogue.providers(name, op, wanted)
                     if rec["name"] not in self.files), None)


def upgrade_status(version, old):
    """Whether an installed package needs conversion, and whether Quarry could not see a newer version."""
    if compare(version, old) <= 0:
        return False, False
    r = subprocess.run(["quarry", "vercmp", for_quarry(version), for_quarry(old)], capture_output=True, text=True)
    indistinguishable = r.returncode == 0 and r.stdout.strip() in ("0", "-1")
    return not indistinguishable, indistinguishable


class Work:
    def __init__(self, prefix="debian", root="/"):
        self.prefix, self.root = prefix, Path(root)
        self.distribution, self.dist = distributions.configured(self.root / "etc/quarry-debian.conf")
        self.installed, self.requested = {}, []
        for info in (self.root / INSTALLED).glob(f"{prefix}-*/info"):
            self.installed[info.parent.name.removeprefix(prefix + "-")] = fields(info.read_text())

    def load(self, fresh, names, i386=False):
        """The catalogue; `fresh` looks for a newer one even if there is one."""
        i386 = i386 or any(n.startswith(I386) or n in WIDE for n in (*self.installed, *names))
        if fresh or not CATALOGUE.exists() or i386 and not Catalogue(CATALOGUE).has_i386():
            say(f"Looking up the packages of {self.dist.title}")
            refresh(CATALOGUE, self.distribution, self.dist, say, i386)
        return Catalogue(CATALOGUE)

    def system(self, catalogue):
        s = System(str(self.root), self.prefix)
        for files in (self.root / INSTALLED).glob("*/files"):
            package = files.parent.name
            owners = s.foreign if package.startswith(self.prefix + "-") else s.native
            for line in files.read_text(errors="replace").splitlines():
                f = line.split("\t")
                if f[0] != "d":
                    owners[f[4]] = package
        for db in (self.root / INDEXES).glob("*.db"):
            for block in db.read_text(errors="replace").split("\n\n"):
                f = fields(block)
                if "name" in f and not f["name"][0].startswith(self.prefix + "-"):
                    for c in f.get("command", []):
                        s.commands.setdefault(c, f["name"][0])
        python, perl = catalogue.get("python3"), catalogue.get("perl-base")
        m = python and re.search(r"\bpython3\.\d+\b", python["depends"])
        s.python = m and m[0]
        s.perl = perl and "perl" + perl["version"].split(":")[-1].split("-")[0].split("+")[0].split("~")[0]
        return s

    def outdated(self, name, rec):
        """Whether `rec` has to be made: it is not installed, or only an older version is."""
        have = self.installed.get(name)
        if not have:
            return True
        old = have["debversion"][0]
        due, indistinguishable = upgrade_status(rec["version"], old)
        if indistinguishable:
            print(f"quarry-debian: {name} {rec['version']} does not look newer than {old} to Quarry; remove and install it to get it", file=sys.stderr)
        return due

    def make(self, catalogue, wanted, files):
        """Downloads and converts what `wanted` needs and this system lacks."""
        system = self.system(catalogue)
        runtimes, names = [n for n in RUNTIMES if n in wanted], []
        for n in wanted:
            if n in system.commands and n not in self.installed and n not in files:
                raise Unavailable(f"Andesite has {n} itself, in the package {system.commands[n]}")
            if n not in RUNTIMES:
                names.append(n)
        self.requested = [n for n in files]
        source = With(catalogue, files)
        content = {r: [RUNTIMES[r] + n for n in RUNTIME if catalogue.get(RUNTIMES[r] + n) is not None] for r in runtimes}
        for r in runtimes:
            names += content[r]
        chosen, needs, native = resolve(source, names, self.dist.title, ("locales",) if languages(self.root) else ())
        if "libc6" in chosen:  # without this package there would be no updates and no languages
            native.setdefault("libc6", set()).add("quarry-debian")
        todo = [chosen[n] for n in chosen if n in files or self.outdated(n, chosen[n])]
        fetch = [r for r in todo if r["name"] not in files]
        DEBS.mkdir(exist_ok=True)
        paths = {r["name"]: DEBS / re.sub(r"[^A-Za-z0-9.+_~-]", "_", r["url"].rsplit("/", 1)[1]) for r in fetch}
        for left in set(DEBS.iterdir()) - set(paths.values()):  # by an attempt that was interrupted
            left.unlink()
        missing = [r for r in fetch if not paths[r["name"]].exists()]
        if missing:
            total, text = sum(r["size"] for r in missing), f"Downloading {len(missing)} packages of {self.dist.title}"
            say(text, 0)
            download([(r["url"], paths[r["name"]], r["size"], r["sha256"]) for r in missing], lambda done: PORCELAIN and say(text, 40 * done / total))
        paths |= {n: Path(r["url"]) for n, r in files.items()}
        blocks, left, count = {}, list(todo), min(4, os.cpu_count() or 1)
        with ThreadPoolExecutor(count) as pool:  # most of the work is hashing and copying, outside Python's lock
            while left:
                batch, left = left[:count * 2], left[count * 2:]
                say("Preparing", 40 + 20 * (1 - len(left) / len(todo)))
                opened = list(pool.map(lambda r: unpack(paths[r["name"]], system, OUT, LIBS32 if r["name"].startswith(I386) else LIBS), batch))
                natives = [settle(u, r, native.get(r["name"], ()), system) for u, r in zip(opened, batch)]
                done_blocks = pool.map(lambda x: write(x[0], x[1], [(d, chosen[d]["version"]) for d in needs[x[1]["name"]]], x[2],
                                                       self.prefix, OUT), zip(opened, batch, natives))
                for r, block in zip(batch, done_blocks):
                    blocks[r["name"]] = block
                for (_, _, blob), r in zip(opened, batch):
                    blob.close()
                    paths[r["name"]].unlink()
        for r in runtimes:
            if r not in self.installed:
                rec = dict(name=r, version="1-1", source="", homepage="", origin=self.distribution, sha256="",
                           summary=f"{'32-bit libraries' if RUNTIMES[r] else 'Libraries'} of {self.dist.title} for AppImages and programs from elsewhere")
                blocks[r] = write(({}, [], None), rec, [(n, chosen[n]["version"]) for n in content[r] if n in chosen], [], self.prefix, OUT)
        return blocks

    def index(self, blocks):
        """Adds what was made before and is still wanted, and writes the index."""
        serial = 0
        try:
            head, *old = (self.root / REPO / "andesite.db").read_text().split("\n\n")
            serial = int(head.removeprefix("serial = "))
        except (OSError, ValueError):
            old = []
        waiting, keep = {}, []
        for block in old:
            f = fields(block)
            n = f["name"][0].removeprefix(self.prefix + "-")
            if n in blocks or not (self.root / REPO / f["file"][0]).exists():
                continue
            waiting[n] = f, block
            have = self.installed.get(n)
            if have and compare(f["debversion"][0], have["debversion"][0]) > 0:
                keep.append(n)
        for n in keep:  # with the packages that these updates need for the first time
            f, block = waiting[n]
            os.symlink("keep", OUT / f["file"][0])  # the helper leaves this one where it is
            blocks[n] = block.rstrip("\n") + "\n"
            for d in f.get("depend", ()):
                d = d.split(">=")[0].removeprefix(self.prefix + "-")
                if d in waiting and d not in keep and d not in self.installed:
                    keep.append(d)
        text = f"serial = {max(int(time.time()), serial + 1)}\n" + "".join("\n" + blocks[n] for n in sorted(blocks))
        (OUT / "andesite.db").write_text(text)
        (OUT / "requested").write_text("".join(f"{self.prefix}-{n}\n" for n in self.requested))


def main(action, names):
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    work = Work()
    files = {r["name"]: r for r in (local(n) for n in names if n.endswith(".deb"))}
    wanted = [n for n in names if not n.endswith(".deb")] + list(files)
    catalogue = work.load(action == "sync", wanted)
    if action == "sync":
        # everything that is installed keeps its place, even if nothing asks for it any more
        wanted = [n for n, f in work.installed.items() if n in RUNTIMES or (f.get("origin") != ["file"] and catalogue.get(n) is not None)]
        if not wanted:
            return work.index({})
    try:
        blocks = work.make(catalogue, wanted, files)
    except Unavailable as e:
        if not e.wide or catalogue.has_i386():
            raise
        blocks = work.make(work.load(False, wanted, True), wanted, files)  # a 64-bit program that asks for a 32-bit one
    except OSError as e:
        if action == "sync":
            raise
        # the catalogue may be older than the archive, which drops superseded packages at once
        say(f"Looking again: {e}")
        blocks = work.make(work.load(True, wanted), wanted, files)
    work.index(blocks)


if __name__ == "__main__":
    try:
        main(sys.argv[1], sys.argv[2:])
    except (Unavailable, ValueError, OSError) as e:
        sys.exit(f"quarry-debian: {e}")
