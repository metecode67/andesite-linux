#!/usr/bin/python3 -IS
"""What quarry calls for the repository "debian":

    helper.py prepare NAME|FILE.deb...   make these packages and what they need
    helper.py sync                       look for newer versions of what is installed, and make them
    helper.py clean                      forget what has been installed
    helper.py generate                   a trigger: write the files that programs need about each other

It runs as root and does as little as possible itself: it starts worker.py without rights and
moves the finished packages to where quarry reads them. quarry checks them again."""
import base64
import ctypes
import fcntl
import hashlib
import os
from pathlib import Path
import pwd
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys

STATE, WORK, HERE = Path("/var/lib/quarry-debian"), Path("/var/cache/quarry-debian"), Path(__file__).resolve().parent
LIBS = ("/usr/lib/x86_64-linux-gnu", "/usr/lib/i386-linux-gnu")
USER = "quarry-debian"


def without_rights(argv, **kw):
    """Runs a program of the foreign packages, or one that reads them. What it leaves running ends too:
    nothing of that user may change a file while this looks at it, or move a link to where it was."""
    try:
        return _run(argv, **kw)
    finally:
        stop_leftovers()


def stop_leftovers():
    _run(["/usr/bin/sh", "-c", "kill -KILL -1"], stderr=subprocess.DEVNULL)  # all that this user may end


def _run(argv, **kw):
    me = pwd.getpwnam(USER)
    libc = ctypes.CDLL(None)

    def prepare():
        libc.prctl(38, 1, 0, 0, 0)  # PR_SET_NO_NEW_PRIVS
        libc.prctl(1, signal.SIGTERM, 0, 0, 0)  # PR_SET_PDEATHSIG

    env = {"PATH": "/usr/bin", "LANG": "C.UTF-8", "HOME": str(WORK)}
    env |= {k: v for k, v in os.environ.items() if k in ("http_proxy", "https_proxy", "no_proxy", "SSL_CERT_FILE", "QUARRY_PORCELAIN")}
    return subprocess.run(argv, user=me.pw_uid, group=me.pw_gid, extra_groups=[], umask=0o022, cwd=WORK, env=env, preexec_fn=prepare,
                          start_new_session=True, **kw)


def results(top, limit=1 << 30):
    """(path, content) of each file in WORK/TOP. A program without rights has made them and may have put a
    link there, or another's file, to have us read a secret: no link is followed, and only its own count."""
    uid, left, flags = pwd.getpwnam(USER).pw_uid, limit, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC

    def below(d, path, depth):
        nonlocal left
        for name in sorted(os.listdir(d)):
            if not re.fullmatch(r"[A-Za-z0-9@+_-][A-Za-z0-9@+_.-]*", name):  # the list of what was written has a path on each line
                continue
            try:
                f = os.open(name, flags, dir_fd=d)
            except OSError:  # a link
                continue
            try:
                st = os.fstat(f)
                if stat.S_ISDIR(st.st_mode) and depth:
                    yield from below(f, f"{path}{name}/", depth - 1)
                elif stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and st.st_uid == uid:
                    with open(f, "rb", closefd=False) as file:
                        data = file.read(left + 1)
                    left -= len(data)
                    if left < 0:
                        raise OSError(f"{top} is larger than it should be")
                    yield path + name, data
            finally:
                os.close(f)

    d = os.open(WORK, flags | os.O_DIRECTORY)
    try:
        for part in top.split("/"):
            up = d
            try:
                d = os.open(part, flags | os.O_DIRECTORY, dir_fd=up)
            except OSError:  # nothing was made, or a link
                return
            finally:
                if d != up:
                    os.close(up)
        yield from below(d, "", 12)
    finally:
        os.close(d)


def reaches(path):
    """Whether no link leads from the directory of a file to another place."""
    return os.path.realpath(path.parent) == str(path.parent)


def write(path, data):
    """Writes a file among those of foreign packages, which can have a link in its place, in that of
    the new file, or on the way there. None is followed. Returns whether the file is there now."""
    if not reaches(path):
        print(f"quarry-debian: {path} was not written, because a link leads away from there", file=sys.stderr)
        return False
    if path.is_symlink() or not path.is_file() or path.read_bytes() != data:
        path.parent.mkdir(mode=0o755, parents=True, exist_ok=True)
        new = path.with_name(path.name + ".new")
        new.unlink(missing_ok=True)
        with open(new, "xb") as f:
            f.write(data)
            os.fchmod(f.fileno(), 0o644)
        new.rename(path)
    return True


def publish():
    """Takes the worker's results. Nothing of that user runs any more, and only plain files count."""
    out, repo = WORK / "out", STATE / "repo"
    repo.mkdir(mode=0o755, parents=True, exist_ok=True)
    d = os.open(out, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    new, keep = [], set()
    for name in os.listdir(d):
        st = os.stat(name, dir_fd=d, follow_symlinks=False)
        if stat.S_ISLNK(st.st_mode):
            keep.add(name)
        elif stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and (name in ("andesite.db", "requested") or re.fullmatch(r"[a-z0-9][A-Za-z0-9._-]*\.qpk", name)):
            new.append(name)
    if "andesite.db" not in new:
        raise OSError("the packages were not finished")
    for old in repo.iterdir():
        if old.name not in keep and old.name != "andesite.db":
            old.unlink()
    for name in sorted(new, key=lambda n: n == "andesite.db"):  # the index comes last
        os.chown(name, 0, 0, dir_fd=d, follow_symlinks=False)
        os.chmod(name, 0o644, dir_fd=d)
        try:
            os.rename(name, repo / name, src_dir_fd=d)
        except OSError:  # another file system
            shutil.copyfile(out / name, repo / (name + ".new"), follow_symlinks=False)
            os.rename(repo / (name + ".new"), repo / name)
    os.close(d)


def clean():
    """Packages that wait as updates stay; the others have done their duty."""
    repo = STATE / "repo"
    have = {}
    for info in Path("/var/lib/quarry/installed").glob("debian-*/info"):
        have[info.parent.name] = re.search(r"^version = (.*)$", info.read_text(), re.M)[1]
    try:
        blocks = (repo / "andesite.db").read_text().split("\n\n")[1:]
    except OSError:
        return
    for block in blocks:
        f = dict(line.split(" = ", 1) for line in block.splitlines() if " = " in line)
        if have.get(f["name"]) == f["version"]:
            (repo / os.path.basename(f["file"])).unlink(missing_ok=True)
    shutil.rmtree(WORK / "out", ignore_errors=True)


def generate():
    """Files that Debian's install scripts would write. Its programs write them here too, but
    without rights and only to a pipe or to the working directory."""
    done = STATE / "generated"
    before = set(done.read_text().splitlines()) if done.exists() else set()
    now = set()

    def keep(path, data):
        if write(path, data):
            now.add(str(path))

    for program, result in [x for d in LIBS for x in ((f"{d}/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders", f"{d}/gdk-pixbuf-2.0/2.10.0/loaders.cache"),
                                                       (f"{d}/libgtk-3-0t64/gtk-query-immodules-3.0", f"{d}/gtk-3.0/3.0.0/immodules.cache"))]:
        if os.access(program, os.X_OK) and Path(result).parent.is_dir():
            r = without_rights([program], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            if r.returncode == 0:
                keep(Path(result), r.stdout)
    bundle = Path("/etc/ssl/certs/ca-certificates.crt")
    if Path("/usr/lib/jvm").is_dir() and bundle.is_file():
        keep(Path("/etc/ssl/certs/java/cacerts"), java_certificates(bundle.read_text()))
    sources = Path("/usr/share/i18n/locales")
    (WORK / "locale").is_dir() and shutil.rmtree(WORK / "locale")
    for name in languages() if sources.is_dir() and os.access("/usr/bin/localedef", os.X_OK) else ():
        target = Path("/usr/lib/locale") / f"{name}.utf8"
        if not (target / "LC_CTYPE").exists():
            without_rights(["/usr/bin/mkdir", "-p", "locale"])
            without_rights(["/usr/bin/localedef", "--no-archive", "-i", name, "-f", "UTF-8", f"{WORK}/locale/{name}.utf8"], stderr=subprocess.DEVNULL)
            for file, data in results(f"locale/{name}.utf8"):
                keep(target / file, data)
        now |= {str(f) for f in target.rglob("*") if f.is_file()}
    # GHC does not look at its packages' files without a list of them
    ghc, packages = Path("/usr/bin/ghc-pkg"), Path("/usr/lib/ghc/lib/package.conf.d")
    if os.access(ghc, os.X_OK) and any(packages.glob("*.conf")):
        (WORK / "ghc").is_dir() and not (WORK / "ghc").is_symlink() and shutil.rmtree(WORK / "ghc")
        r = without_rights(["/usr/bin/sh", "-c", 'mkdir ghc && cp "$1"/*.conf ghc/ && ghc-pkg recache --package-db=ghc', "sh", str(packages)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        made = dict(results("ghc")).get("package.cache") if r.returncode == 0 else None
        if made:
            keep(packages / "package.cache", made)
        elif str(packages / "package.cache") in before:  # better than none
            now.add(str(packages / "package.cache"))
    sys.path.insert(0, str(HERE))
    import tex
    made = WORK / "tex"
    made.is_dir() and not made.is_symlink() and shutil.rmtree(made)
    now |= {str(p) for p in tex.generate(keep, before, lambda what, to: not without_rights([sys.executable, "-I", str(HERE / "tex.py"), what, to]).returncode, results)}
    made.is_dir() and not made.is_symlink() and shutil.rmtree(made)
    for old in before - now:
        path = Path(old)
        if not reaches(path):
            continue
        path.unlink(missing_ok=True)
        for up in path.parents:
            try:
                up.rmdir()
            except OSError:
                break
    if now != before:
        done.write_text("".join(f"{p}\n" for p in sorted(now)))


def java_certificates(text):
    """The authorities that Andesite trusts, in the format of Java's keytool (JKS). Its checksum has
    a password that is the same everywhere, so it only finds damage."""
    found = [base64.b64decode(c) for c in re.findall("-----BEGIN CERTIFICATE-----(.*?)-----END", text, re.S)]
    field = lambda b: struct.pack(">H", len(b)) + b
    data = struct.pack(">III", 0xFEEDFEED, 2, len(found))
    for i, c in enumerate(found):
        data += struct.pack(">I", 2) + field(b"ca-%d" % i) + bytes(8) + field(b"X.509") + struct.pack(">I", len(c)) + c
    return data + hashlib.sha1("changeit".encode("utf-16-be") + b"Mighty Aphrodite" + data).digest()


def languages():
    try:
        text = Path("/etc/locale.conf").read_text()
    except OSError:
        return []
    return sorted(set(re.findall(r"^(?:LANG|LC_[A-Z]+)=[\"']?([a-z]{2,3}_[A-Z]{2}(?:@[a-z]+)?)\.(?:UTF-8|utf8)", text, re.M)))


def used(root="/"):
    """Andesite comes with this package. Somebody who does not use it should not have its list fetched
    by the daily check, so the first one comes when Software opens, or with "quarry sync"."""
    root = Path(root)
    return (root / "var/cache/quarry-debian/catalogue.db").exists() or any((root / "var/lib/quarry/installed").glob("debian-*"))


def main(action, *names):
    if os.geteuid() != 0:
        raise PermissionError("this is called by quarry")
    if action == "sync" and "QUARRY_AUTOMATIC" in os.environ and not used():
        return 0
    me = pwd.getpwnam(USER)
    for d in (STATE, WORK):
        d.mkdir(mode=0o755, parents=True, exist_ok=True)
    os.chown(WORK, me.pw_uid, me.pw_gid)
    if action != "clean":
        stop_leftovers()
    if action == "generate":
        return generate()
    lock = os.open(STATE / "lock", os.O_CREAT | os.O_RDWR | os.O_CLOEXEC, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX)
    if action == "clean":
        return clean()
    if action not in ("sync", "prepare"):
        raise ValueError("unknown action")
    args = []
    for i, name in enumerate(names):
        if name.startswith("/"):  # the worker cannot read everything that the user can
            copy = f"local-{i}.deb"
            (WORK / copy).unlink(missing_ok=True)
            with open(name, "rb") as source, open(WORK / copy, "xb") as out:
                if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
                    raise ValueError(f"{name} is not a file")
                shutil.copyfileobj(source, out, 1 << 20)
            os.chown(WORK / copy, me.pw_uid, me.pw_gid)
            name = copy
        args.append(name)
    r = without_rights([sys.executable, "-I", "-c", f"import sys; sys.path.insert(0, {str(HERE)!r}); import runpy; "
                        f"runpy.run_path({str(HERE / 'worker.py')!r}, run_name='__main__')", action, *args])
    if r.returncode:
        return 1
    publish()
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(*sys.argv[1:]))
    except (OSError, ValueError, KeyError, TypeError) as e:
        sys.exit(f"quarry-debian: {e}")
