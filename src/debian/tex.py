"""What Debian's tex-common does after every change of TeX Live: one list from what each package
has, the index of all files, the map of the fonts, and the formats that LaTeX and others start with.

What reads the packages' files or starts their programs runs without rights, as this file's own
process: a link in a package must not lead somebody with more rights to a secret."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys

HAVE, VAR = Path("/var/lib/quarry/installed"), Path("/var/lib/texmf")
TREES = {Path("/usr/share/texlive/texmf-dist"): "TEXLIVEDIST", Path("/usr/share/texmf"): "TEXMFMAIN"}
LISTS = (("fmtutil-cnf", "fmtutil.cnf", "fmtutil-hdr.cnf"), ("fontmap-cfg", "updmap.cfg", "updmap-hdr.cfg"))


def index(tree):
    """As from mktexlsr. Without it TeX finds nothing in the trees that do not change."""
    out = ["% ls-R -- maintained by MkTeXls-R; do not change this line.\n"]
    for at, dirs, files in os.walk(tree):
        dirs[:] = sorted(d for d in dirs if d[0] != ".")
        out.append(f"{'./' + os.path.relpath(at, tree) if at != str(tree) else './'}:\n")
        out += [f"{n}\n" for n in sorted(dirs + files) if n[0] != "." and n != "ls-R"] + ["\n"]
    return "".join(out).encode()


def lists(parts, web2c):
    """{name: content}. The packages have their lines in PARTS/KIND/TREE/PACKAGE."""
    out = {}
    for kind, name, head in LISTS:
        for tree, suffix in (("texlive", "TEXLIVEDIST"), ("", "DEBIAN")):
            files = [f for f in sorted((parts / kind / tree).glob("*")) if f.is_file()]
            first = [web2c / head] if tree and (web2c / head).is_file() else []
            out[f"{name}-{suffix}"] = b"\n".join(f.read_bytes() for f in first + files)
    return out


def make(what, to):
    """Without rights. "lists" has to be in its place before the programs can make the "formats"."""
    to.mkdir(parents=True)
    if what == "lists":
        for name, content in lists(Path("/usr/share/tex-common/parts"), next(iter(TREES)) / "web2c").items():
            (to / name).write_bytes(content)
        for tree, suffix in TREES.items():
            if tree.is_dir():
                (to / f"ls-R-{suffix}").write_bytes(index(tree))
        return
    where = {k: f"{to}/{d}" for d in ("var", "config") for k in (f"TEXMF{d.upper()}", f"TEXMFSYS{d.upper()}")}
    failed = 0
    for command in (["updmap", "--sys", "--quiet"], ["fmtutil", "--sys", "--all", "--quiet"]):
        if os.access(f"/usr/bin/{command[0]}", os.X_OK):
            failed |= subprocess.run(command, env=os.environ | where, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    sys.exit(bool(failed))


def generate(keep, known, run, results):
    """keep(path, content) writes a file. `known` are the files of last time, and come back if nothing
    has changed. run(WHAT, TO) calls make() without rights and says whether all went well, and results(TO) has
    the files that it made. Otherwise the earlier ones stay where there is no new one, and it is tried again."""
    if not os.access("/usr/bin/kpsewhich", os.X_OK):
        return []
    state = hashlib.sha256()
    for info in sorted(HAVE.glob("debian-*tex*/info")) + sorted(HAVE.glob("debian-*font*/info")):
        state.update(info.read_bytes())
    mine, stamp = [Path(p) for p in known if Path(p).is_relative_to(VAR)], VAR / "state"
    if mine and stamp.is_file() and stamp.read_text() == state.hexdigest() and all(p.is_file() for p in mine):
        return mine
    good = True
    for what, result in (("lists", "tex/lists"), ("formats", "tex/formats/var")):
        good &= run(what, f"tex/{what}")
        for name, content in results(result):
            if not name.endswith(".log"):
                keep(VAR / name, content)
    keep(VAR / "ls-R", index(VAR))
    if good:
        keep(stamp, state.hexdigest().encode())
    return [] if good else [p for p in mine if p != stamp and p.is_file()]


if __name__ == "__main__":
    make(sys.argv[1], Path(sys.argv[2]).absolute())
