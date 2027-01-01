"""Shared library of the Andesite build tools (mkpkg, fetch, buildall, mkrepo, lint).

Standard library only. Needs on the host: bash, curl, tar, patch, zstd, unshare.
"""
import collections
import contextlib
import ctypes
import fcntl
import gzip
import hashlib
import io
import json
import lzma
import os
import posixpath
import re
import shlex
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import types
import urllib.parse
import zipfile
import zlib
from pathlib import Path

TOP = Path(__file__).resolve().parents[2]
PACKAGES = Path(os.environ.get("ANDESITE_PACKAGES", TOP / "packages")).resolve()
BUILD = Path(os.environ.get("ANDESITE_BUILD", TOP / "build")).resolve()
SOURCES, WORK, REPO, LOGS = (BUILD / d for d in ("sources", "work", "repo", "logs"))
STAGE1 = BUILD / "stage1"
LAYERS = WORK / ".layers"
LOCKS = WORK / ".locks"
KEYS = TOP / "keys"
DB = "andesite.db"

# Directories that are symlinks on a Andesite system, and where their files go.
MERGED = [("bin", "usr/bin"), ("sbin", "usr/bin"), ("usr/sbin", "usr/bin"),
          ("lib64", "usr/lib"), ("usr/lib64", "usr/lib"), ("lib", "usr/lib")]
TOPLEVEL = {"usr", "etc", "var", "boot", "opt", "root", "home", "srv", "mnt", "media",
            "run", "proc", "sys", "dev", "tmp", "bin", "sbin", "lib", "lib64"}
NAME_RE = re.compile(r"^[a-z0-9][a-z0-9+._-]*$")
DEP_RE = re.compile(r"^([a-z0-9][a-z0-9+._-]*?)(?:(>=|<=|=|>|<)([A-Za-z0-9.+_~:-]+))?$")


class Error(Exception):
    pass


def say(msg):
    c = ("\033[1;34m", "\033[0m") if sys.stderr.isatty() else ("", "")
    print(f"{c[0]}==>{c[1]} {msg}", file=sys.stderr, flush=True)


def warn(msg):
    c = ("\033[1;33m", "\033[0m") if sys.stderr.isatty() else ("", "")
    print(f"{c[0]}warning:{c[1]} {msg}", file=sys.stderr, flush=True)


def main(func):
    """Run a tool's main function with uniform error handling."""
    def interrupted(signum, _frame):
        raise KeyboardInterrupt(signum)
    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGHUP, interrupted)
    try:
        sys.exit(func() or 0)
    except Error as e:
        print(f"error: {e}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print("interrupted", file=sys.stderr)
        sys.exit(130)


def make_dirs():
    for d in (SOURCES, WORK, REPO, LOGS, LAYERS, LOCKS):
        d.mkdir(parents=True, exist_ok=True)


@contextlib.contextmanager
def lock(name, shared=False, wait_msg=None, cancel=None):
    LOCKS.mkdir(parents=True, exist_ok=True)
    with open(LOCKS / name, "a") as f:
        kind = fcntl.LOCK_SH if shared else fcntl.LOCK_EX
        try:
            fcntl.flock(f, kind | fcntl.LOCK_NB)
        except BlockingIOError:
            if wait_msg:
                say(wait_msg)
            if cancel is None:
                fcntl.flock(f, kind)
            else:
                # An independent fetch/build may own this lock. Don't wait for
                # its download to finish after the current command is stopped.
                delay = 0.002
                while True:
                    cancel.wait(delay)
                    delay = min(delay * 2, 0.05)
                    try:
                        fcntl.flock(f, kind | fcntl.LOCK_NB)
                        break
                    except BlockingIOError:
                        pass
        if cancel is not None:
            cancel.check()
        yield


@contextlib.contextmanager
def open_archive(path):
    """Pin a regular archive before opening it, including a linked cache file."""
    try:
        fd = os.open(path, os.O_PATH)
        try:
            if not stat.S_ISREG(os.fstat(fd).st_mode):
                raise Error(f"{path}: not a regular file")
            # O_PATH never opens a device or waits on a FIFO. Reopen exactly
            # the checked inode, not a path that may have been replaced.
            archive = open(f"/proc/self/fd/{fd}", "rb")
        finally:
            os.close(fd)
    except OSError as e:
        raise Error(f"cannot read {path}: {e}") from None
    with archive:
        yield archive


def sha256_file(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def write_atomic(path, data):
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix=".tmp.")
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.chmod(tmp, 0o644)
    os.rename(tmp, path)


# --- configuration and recipes ------------------------------------------------

def distro_conf():
    conf = {}
    for line in (TOP / "distro.conf").read_text().splitlines():
        m = re.match(r'([A-Z_0-9]+)="?(.*?)"?$', line)
        if m:
            conf[m[1]] = m[2]
    return conf


_DUMP = r'''
set -eu
. "$1/distro.conf"
RECIPE=$2 SRC=/build/src PKG=/build/pkg JOBS=1 TARGET=$DISTRO_TARGET
for f in prepare build check package; do unset -f "$f"; done
name= version= release=1 summary= url= license=
sources=() sha256=() depends=() makedepends=() provides=() conflicts=() replaces=()
conffiles=() options=() subpackages=()
. "$2/recipe.sh"
s() { printf 's\0%s\0%s\0' "$1" "$2"; }
a() { local n=$1; shift; printf 'a\0%s\0%s\0' "$n" "$#"; [ $# = 0 ] || printf '%s\0' "$@"; }
for v in name version release summary url license; do s "$v" "${!v}"; done
for v in sources sha256 depends makedepends provides conflicts replaces conffiles options subpackages; do
    declare -n r=$v; a "$v" "${r[@]}"
done
for p in "${subpackages[@]}"; do
    u=${p//[-.+]/_}
    v=summary_$u; [ -z "${!v+x}" ] || s "$v" "${!v}"
    for k in depends provides conflicts replaces conffiles; do
        v=${k}_$u
        if declare -p "$v" >/dev/null 2>&1; then declare -n r2=$v; a "$v" "${r2[@]}"; unset -n r2; fi
    done
done
for f in prepare build check package "${subpackages[@]/#/package_}"; do
    if declare -F "${f//[-.+]/_}" >/dev/null; then s "fn:${f//[-.+]/_}" 1; fi
done
'''


_FAST_SCALARS = ("name", "version", "release", "summary", "url", "license")
_FAST_ARRAYS = ("sources", "sha256", "depends", "makedepends", "provides", "conflicts",
                "replaces", "conffiles", "options", "subpackages")
_FAST_SUBARRAYS = ("depends", "provides", "conflicts", "replaces", "conffiles")
# Only literal no-op recipe functions can be recognized without a Bash parser.
_FAST_NOOP_FUNC = re.compile(
    r"[ \t]*(prepare|build|check|package(?:_[A-Za-z0-9_]+)?)[ \t]*\(\)[ \t]*\{[ \t]+:[ \t]*;[ \t]+\}")
_FAST_ASSIGN = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)=")


class _Unsupported(Exception):
    pass


def _fast_lookup(raw, env, name):
    if name in raw:
        kind, value = raw[name]
        if kind != "s":
            raise _Unsupported
        return value
    if name in env:
        return env[name]
    raise _Unsupported


def _fast_expansion(text, i, raw, env):
    """Expand the simple $name and ${name...} forms found in recipe metadata."""
    if i + 1 >= len(text) or text[i] != "$":
        raise _Unsupported
    if text[i + 1] == "{":
        rest = text[i + 2:]
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)\}", rest)
        if m:
            return _fast_lookup(raw, env, m[1]), i + 2 + m.end()
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)%\.\*\}", rest)
        if m:
            value = _fast_lookup(raw, env, m[1])
            dot = value.rfind(".")
            return (value[:dot] if dot >= 0 else value), i + 2 + m.end()
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)//\./_\}", rest)
        if m:
            return _fast_lookup(raw, env, m[1]).replace(".", "_"), i + 2 + m.end()
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*):(\d+):(\d+)\}", rest)
        if m:
            value = _fast_lookup(raw, env, m[1])
            start, length = int(m[2]), int(m[3])
            return value[start:start + length], i + 2 + m.end()
        raise _Unsupported
    m = re.match(r"[A-Za-z_][A-Za-z0-9_]*", text[i + 1:])
    if not m:
        raise _Unsupported
    return _fast_lookup(raw, env, m[0]), i + 1 + m.end()


def _fast_double(text, i, raw, env):
    parts, n = [], len(text)
    while i < n:
        c = text[i]
        if c == '"':
            return "".join(parts), i + 1
        if c == "\\":
            if i + 1 >= n:
                raise _Unsupported
            nxt = text[i + 1]
            if nxt == "\n":
                i += 2
            elif nxt in '$`"\\':
                parts.append(nxt)
                i += 2
            else:
                parts.append("\\")
                i += 1
            continue
        if c == "$":
            if text[i + 1:i + 2] in ("(", "'", '"', "`"):
                raise _Unsupported
            value, i = _fast_expansion(text, i, raw, env)
            parts.append(value)
            continue
        if c == "`":
            raise _Unsupported
        parts.append(c)
        i += 1
    raise _Unsupported


def _fast_word(text, i, raw, env, in_array):
    parts, n, start = [], len(text), i
    while i < n:
        c = text[i]
        if c in " \t\r\n" or in_array and c == ")":
            break
        if c == "'":
            j = text.find("'", i + 1)
            if j < 0:
                raise _Unsupported
            parts.append(text[i + 1:j])
            i = j + 1
        elif c == '"':
            value, i = _fast_double(text, i + 1, raw, env)
            parts.append(value)
        elif c == "\\":
            if i + 1 >= n:
                raise _Unsupported
            if text[i + 1] == "\n":
                i += 2
            else:
                parts.append(text[i + 1])
                i += 2
        elif c == "$":
            if in_array:
                raise _Unsupported  # unquoted expansions can split or glob in an array assignment
            value, i = _fast_expansion(text, i, raw, env)
            parts.append(value)
        elif c == "`" or c == "#" or c in "(){};|&<>":
            # Shell operators delimit assignments/commands even without spaces.
            raise _Unsupported
        else:
            if c == "~" or in_array and c in "*?[":
                raise _Unsupported
            parts.append(c)
            i += 1
    if i == start:
        raise _Unsupported
    return "".join(parts), i


def _fast_array(text, i, raw, env):
    values, n = [], len(text)
    while True:
        while i < n:
            c = text[i]
            if c in " \t\r\n":
                i += 1
            elif c == "\\" and text[i + 1:i + 2] == "\n":
                # Bash removes an unquoted line continuation before a word starts.
                i += 2
            elif c == "#":
                j = text.find("\n", i)
                i = n if j < 0 else j + 1
            else:
                break
        if i >= n:
            raise _Unsupported
        if text[i] == ")":
            return values, i + 1
        value, i = _fast_word(text, i, raw, env, True)
        values.append(value)


def _fast_scalar(text, i, raw, env):
    if i >= len(text) or text[i] in " \t\r\n":
        return "", i
    if text[i] == "#":
        raise _Unsupported
    return _fast_word(text, i, raw, env, False)


def _fast_distro(top):
    text = (Path(top) / "distro.conf").read_bytes().decode("utf-8")
    if "\r" in text or "\0" in text:
        raise _Unsupported
    env = {}
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)=(.*)$", line)
        if not m:
            raise _Unsupported
        value, i = _fast_word(m[2], 0, {}, {}, False)
        if m[2][i:].strip():
            raise _Unsupported
        env[m[1]] = value
    return env


def _fast_recipe(directory, top):
    """Read the plain assignment/function recipes directly; None means use bash.

    Recipes are Bash. Complex functions, command operators, unusual quoting and
    expansions must go through _DUMP; balancing braces is not a syntax check.
    Only plain metadata and literal no-op lifecycle functions are fast-pathed.
    """
    try:
        text = (Path(directory) / "recipe.sh").read_bytes().decode("utf-8")
        if "\r" in text or "\0" in text:
            return None
        env = _fast_distro(top)
        env.update(RECIPE=str(directory), SRC="/build/src", PKG="/build/pkg", JOBS="1")
        if "DISTRO_TARGET" not in env:
            return None
        env["TARGET"] = env["DISTRO_TARGET"]
        raw = {k: ("s", v) for k, v in (("name", ""), ("version", ""), ("release", "1"),
                                        ("summary", ""), ("url", ""), ("license", ""))}
        raw.update({k: ("a", []) for k in _FAST_ARRAYS})
        functions = set()
        i, n = 0, len(text)
        while True:
            while i < n:
                c = text[i]
                if c in " \t\r\n":
                    i += 1
                elif c == "#":
                    j = text.find("\n", i)
                    i = n if j < 0 else j + 1
                else:
                    break
            if i >= n:
                break
            m = _FAST_NOOP_FUNC.match(text, i)
            if m:
                functions.add(m[1])
                i = m.end()
                j = i
                while j < n and text[j] in " \t\r":
                    j += 1
                if j < n and (text[j] not in "\n#" or text[j] == "#" and j == i):
                    return None
                i = j
                continue
            m = _FAST_ASSIGN.match(text, i)
            if not m:
                return None
            var, i = m[1], m.end()
            if i < n and text[i] == "(":
                values, i = _fast_array(text, i + 1, raw, env)
                raw[var] = ("a", values)
                array = True
            else:
                value, i = _fast_scalar(text, i, raw, env)
                raw[var] = ("s", value)
                array = False
            j = i
            while j < n and text[j] in " \t\r":
                j += 1
            if j < n and not array:
                m = _FAST_ASSIGN.match(text, j)
                if m and text[m.end():m.end() + 1] != "(":
                    i = j
                    continue
            if j < n and text[j] == "#":
                if j == i:
                    return None
            elif j < n and text[j] != "\n":
                return None
            i = j
        vars = {}
        for key in _FAST_SCALARS:
            kind, value = raw[key]
            if kind != "s":
                return None
            vars[key] = value
        for key in _FAST_ARRAYS:
            kind, value = raw[key]
            if kind != "a":
                return None
            vars[key] = list(value)
        for package in raw["subpackages"][1]:
            suffix = re.sub(r"[-.+]", "_", package)
            key = "summary_" + suffix
            if key in raw:
                kind, value = raw[key]
                if kind != "s":
                    return None
                vars[key] = value
            for field in _FAST_SUBARRAYS:
                key = field + "_" + suffix
                if key in raw:
                    kind, value = raw[key]
                    if kind != "a":
                        return None
                    vars[key] = list(value)
        for fn in ["prepare", "build", "check", "package"] + ["package_" + p for p in raw["subpackages"][1]]:
            suffix = re.sub(r"[-.+]", "_", fn)
            if suffix in functions:
                vars["fn:" + suffix] = "1"
        return vars
    except (_Unsupported, OSError, UnicodeError):
        return None


class Recipe:
    def __init__(self, name):
        self.dir = PACKAGES / name
        if not (self.dir / "recipe.sh").is_file():
            raise Error(f"no recipe packages/{name}/recipe.sh")
        vars = _fast_recipe(self.dir, TOP)
        if vars is None:
            r = subprocess.run(["bash", "-c", _DUMP, "recipe", str(TOP), str(self.dir)],
                               capture_output=True, text=True,
                               env={"PATH": os.environ["PATH"], "LC_ALL": "C"})
            if r.returncode:
                raise Error(f"{name}: cannot read recipe.sh:\n{r.stderr.strip()}")
            vars, tok = {}, iter(r.stdout.split("\0"))
            for kind in tok:
                if kind == "s":
                    key = next(tok)
                    vars[key] = next(tok)
                elif kind == "a":
                    key, n = next(tok), int(next(tok))
                    vars[key] = [next(tok) for _ in range(n)]
                elif kind:
                    raise Error(f"{name}: recipe.sh must not print anything")
        self.vars = vars
        v = self.vars
        self.name, self.version, self.release = v["name"], v["version"], v["release"]
        self.summary, self.url, self.license = v["summary"], v["url"], v["license"]
        self.depends, self.makedepends = v["depends"], v["makedepends"]
        self.options, self.subpackages = v["options"], v["subpackages"]
        if self.name != name:
            raise Error(f"{name}: recipe says name={self.name}")
        for p in [self.name] + self.subpackages:
            if not NAME_RE.match(p):
                raise Error(f"{name}: bad package name {p!r}")
        if not re.match(r"^[A-Za-z0-9.+_~]+$", self.version) or not self.release.isdigit():
            raise Error(f"{name}: bad version {self.version}-{self.release} (no dashes; release is a number)")

    @property
    def fullversion(self):
        return f"{self.version}-{self.release}"

    def has(self, fn):
        return "fn:" + re.sub(r"[-.+]", "_", fn) in self.vars

    def sub(self, key, pkg):
        """Value of a field for a subpackage, or None when not overridden."""
        return self.vars.get(key + "_" + re.sub(r"[-.+]", "_", pkg))

    @property
    def hash(self):
        h = hashlib.sha256()
        files = [(p, p.relative_to(self.dir).as_posix()) for p in sorted(self.dir.rglob("*"))]
        for fn, url, _ in self.source_list():
            if url is None and fn.startswith("/"):
                p = Path(fn)
                files += [(q, q.relative_to(TOP).as_posix()) for q in ([p] if p.is_file() else sorted(p.rglob("*")))]
        for p, rel in files:
            if p.is_symlink():
                h.update(f"l {rel} {os.readlink(p)}\n".encode())
            elif p.is_file():
                h.update(f"f {rel} {p.stat().st_mode & 0o100:o} {sha256_file(p)}\n".encode())
        return h.hexdigest()

    @property
    def is_meta(self):
        return not self.vars["sources"] and not self.has("package")

    def source_list(self):
        """[(filename, url or None, sha256 or None)]"""
        out, sums = [], list(self.vars["sha256"])
        for s in self.vars["sources"]:
            fn, sep, url = s.partition("::")
            if fn == "tree" and sep:  # a file or directory of this repository
                p = (TOP / url).resolve()
                if not p.is_relative_to(TOP) or p.is_relative_to(BUILD) or not p.exists():
                    raise Error(f"{self.name}: no {url} in the source tree")
                out.append((str(p), None, None))
                continue
            if not sep:
                url = s
                fn = os.path.basename(urllib.parse.urlparse(s).path) if "://" in s else s
            if "://" not in url:
                if not (self.dir / s).is_file():
                    raise Error(f"{self.name}: local source {s} is not in the recipe directory")
                out.append((s, None, None))
                continue
            if not sums:
                raise Error(f"{self.name}: no sha256 for {url}")
            if not fn or "/" in fn:
                raise Error(f"{self.name}: bad source file name in {s}")
            out.append((fn, url, sums.pop(0)))
        if sums:
            raise Error(f"{self.name}: more sha256 entries than URL sources")
        return out


def all_recipes():
    return sorted(p.parent.name for p in PACKAGES.glob("*/recipe.sh"))


# --- sources ------------------------------------------------------------------

ALPINE = "https://distfiles.alpinelinux.org/distfiles/edge/"


def candidate_urls(url, filename, *, pinned):
    urls = [url]
    # The checksum decides what is accepted, so the order is free: ftp.gnu.org is often out of reach.
    gnu, mirror = "https://ftp.gnu.org/gnu/", "https://mirrors.kernel.org/gnu/"
    if url.startswith(gnu):
        urls.insert(0, mirror + url[len(gnu):])
    elif url.startswith(mirror):
        urls.append(gnu + url[len(mirror):])
    for a, b in (("https://www.kernel.org/pub/", "https://cdn.kernel.org/pub/"),):
        if url.startswith(a):
            urls.append(b + url[len(a):])
        elif url.startswith(b):
            urls.append(a + url[len(b):])
    mirror = os.environ.get("ANDESITE_SOURCE_MIRROR")
    if mirror:
        base = mirror.rstrip("/") + "/"
        # A source bundle has the cache filenames, including NAME::URL aliases.
        cache_name = urllib.parse.quote(filename, safe="")
        urls.append(base + cache_name)
        # Legacy mirrors use upstream basenames. For an alias, only a pin can
        # distinguish another project's archive with the same basename.
        upstream_name = os.path.basename(urllib.parse.urlsplit(url).path)
        if upstream_name and upstream_name != cache_name and (pinned or upstream_name == filename):
            urls.append(base + upstream_name)
    # PipeWire publishes a mirror on GitHub. The archive may be repacked, so
    # retain the original filename and pin, and try it only for verified fetches
    # of the matching stable tag. Keep an explicitly configured mirror first.
    tag = re.fullmatch(r"https://gitlab[.]freedesktop[.]org/pipewire/pipewire/-/archive/"
                       r"([0-9]+[.][0-9]+[.][0-9]+)/pipewire-\1[.]tar[.]gz", url)
    if pinned and tag:
        urls.append(f"https://github.com/PipeWire/pipewire/archive/refs/tags/{tag[1]}.tar.gz")
    # Alpine keeps the unchanged upstream archive of nearly every version that it packages. Only a
    # pin tells that it is the same file.
    if pinned and not generated(url) and url.startswith("https://") and not url.startswith(ALPINE):
        urls.append(ALPINE + urllib.parse.quote(filename, safe=""))
    return urls


CONTENT = "content:"


def generated(url):
    """GitLab packs these archives on request, and the same commit does not always give the same bytes."""
    return "/-/archive/" in url


def content_hash(archive=None, *, fileobj=None):
    """Hash of what a source archive holds: names below its top directory, types, executable bits, data."""
    entries, tops = [], set()
    try:
        with tarfile.open(archive, fileobj=fileobj) as t:
            for m in t:
                top, _, name = m.name.partition("/")
                tops.add(top)
                if m.isfile():
                    h = hashlib.sha256()
                    f = t.extractfile(m)
                    while block := f.read(1 << 20):
                        h.update(block)
                    entries.append(("x" if m.mode & 0o100 else "f", name, h.hexdigest()))
                elif m.issym():
                    entries.append(("l", name, m.linkname))
                elif m.isdir():
                    entries.append(("d", name, ""))
                else:
                    return None
    except (tarfile.TarError, EOFError, OSError, zlib.error, lzma.LZMAError):
        return None
    if len(tops) != 1 or tops & {"", ".", ".."}:
        return None
    return hashlib.sha256(repr(sorted(entries)).encode()).hexdigest()


class _FetchReader:
    """Check for interruption between reads without changing what is hashed."""
    def __init__(self, fileobj, cancel):
        self.fileobj = fileobj
        self.cancel = cancel

    def __getattr__(self, name):
        return getattr(self.fileobj, name)

    def read(self, *args):
        self.cancel.check()
        return self.fileobj.read(*args)

    def readinto(self, buf):
        self.cancel.check()
        return self.fileobj.readinto(buf)


def source_hash(path, content, *, cancel=None):
    """What a recipe's sha256 entry is compared with: of the file, or with "content:" of what is in it."""
    with open_archive(path) as archive:
        if cancel is not None:
            archive = _FetchReader(archive, cancel)
        if content:
            return CONTENT + (content_hash(fileobj=archive) or "unreadable")
        return hashlib.file_digest(archive, "sha256").hexdigest()


# Less than 250 kB/s for a quarter of a minute: ask the next server.
QUICK = ("--connect-timeout", "10", "--speed-limit", "250000", "--speed-time", "15")
PATIENT = ("--connect-timeout", "30", "--speed-limit", "500", "--speed-time", "60", "--retry", "2")


class FetchControl:
    """Cancel this command's transfer children and interrupt retry/lock waits."""

    def __init__(self):
        self.stopped = threading.Event()
        self.mutex = threading.Lock()
        self.children = set()

    def check(self):
        if self.stopped.is_set():
            raise KeyboardInterrupt

    def wait(self, seconds):
        if self.stopped.wait(seconds):
            raise KeyboardInterrupt

    def cancel(self):
        # Serialize with launching a child, so a late transfer cannot escape.
        with self.mutex:
            self.stopped.set()
            for child in self.children:
                child.kill()

    def curl(self, args):
        with self.mutex:
            self.check()
            child = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.children.add(child)
        try:
            with child:
                out, err = child.communicate()
        finally:
            with self.mutex:
                self.children.discard(child)
        self.check()
        # The foreground process group may receive Ctrl-C before the main
        # thread unwinds its executor. A stopped curl isn't a failed mirror.
        if child.returncode in (-signal.SIGINT, -signal.SIGTERM, -signal.SIGHUP):
            raise KeyboardInterrupt
        return subprocess.CompletedProcess(args, child.returncode, out, err)


def download(url, dest, want=None, *, cancel=None):
    part = dest.with_name(f".{dest.name}.{os.getpid()}.part")
    bad = dest.with_name(dest.name + ".mismatch")
    mismatched = False

    def get(u, *options):
        """(hash of what came, or None; how often this server may be asked in all)"""
        nonlocal mismatched
        # Not --fail-with-body: an error page must never become a source.
        args = ["curl", "-fsSL", "--proto", "=https,http,ftp", *options,
                "-w", "%{http_code}", "-o", str(part), "--", u]
        r = cancel.curl(args) if cancel is not None else subprocess.run(args, capture_output=True, text=True)
        code = r.stdout.strip()
        if r.returncode:
            warn(f"{u}: {r.stderr.strip()}")
            return None, {"403": 0, "404": 0, "410": 0, "429": 6}.get(code, 3)
        got = source_hash(part, want.startswith(CONTENT) if want else generated(url), cancel=cancel)
        if cancel is not None:
            cancel.check()
        if want is None or got == want:
            part.replace(dest)
            return got, 0
        part.replace(bad)
        mismatched = True
        warn(f"{u}: sha256 mismatch (expected {want}, got {got})")
        return None, 0

    try:
        candidates = candidate_urls(url, dest.name, pinned=want is not None)
        if len(candidates) > 1:
            # A server that does not answer or only trickles must not hold up the build while
            # another one has the file. Each gets one quick try first.
            again = []
            for u in candidates:
                say(f"fetching {u}")
                got, tries = get(u, *QUICK)
                if got:
                    return got
                if tries:
                    again.append(u)
            candidates = again
        for u in candidates:
            say(f"fetching {u}")
            done = 0
            while True:
                got, tries = get(u, *PATIENT)  # curl itself tries three times
                if got:
                    return got
                done += 1
                if done >= tries:
                    break
                if tries > 3:
                    say("rate limited (429), waiting a minute")
                    if cancel is not None:
                        cancel.wait(60)
                    else:
                        time.sleep(60)
        if mismatched:
            raise Error(f"cannot download a verified source for {url}: sha256 mismatch; "
                        f"last invalid download kept as {bad.name}")
        raise Error(f"cannot download {url}")
    finally:
        part.unlink(missing_ok=True)


def fetch(recipe, verify=True, *, cancel=None):
    make_dirs()
    result = []
    for fn, url, want in recipe.source_list():
        if cancel is not None:
            cancel.check()
        if url is None:
            result.append((recipe.dir / fn, None))
            continue
        dest = SOURCES / fn
        with lock("src." + fn, wait_msg=f"waiting for another download of {fn}", cancel=cancel):
            content = want.startswith(CONTENT) if verify else generated(url)
            got = source_hash(dest, content, cancel=cancel) if dest.exists() else None
            if cancel is not None:
                cancel.check()
            if got is not None and verify and got != want:
                bad = dest.with_name(dest.name + ".mismatch")
                dest.rename(bad)
                warn(f"{fn} in build/sources has the wrong sha256; moved to {bad.name}, fetching again")
                got = None
            if got is None:
                got = download(url, dest, want if verify else None, cancel=cancel)
        result.append((dest, got))
    return result


def check_member(name):
    p = os.path.normpath(name)
    if name.startswith("/") or p == ".." or p.startswith("../"):
        raise Error(f"unsafe path in archive: {name}")


def check_zip_link(root, member, target):
    # Check both the lexical target and its resolution through existing links.
    check_member(posixpath.normpath(posixpath.join(str(member.relative_to(root).parent), target)))
    try:
        if target and (member.parent / target).resolve().is_relative_to(root):
            return
    except (OSError, RuntimeError, ValueError):
        pass
    raise Error(f"unsafe path in archive: {member.relative_to(root)}")


def check_tar(archive, dest):
    """Check tar members before extraction; return its symbolic links."""
    root = Path(dest).resolve()
    entries, links, hardlinks = [], [], []
    try:
        members = _tar_members(archive)
        for m in members:
            name = m.name
            check_member(name)
            raw = name.split("/")
            parts = [p for p in raw if p not in ("", ".")]
            if ".." in raw:
                raise Error(f"unsafe path in archive: {name}")
            if not parts:
                if m.isdir():
                    continue
                raise Error(f"unsafe path in archive: {name}")
            rel = "/".join(parts)
            for i in range(1, len(parts) + 1):
                # Other archives may already have populated the source tree.
                if root.joinpath(*parts[:i]).is_symlink():
                    raise Error(f"unsafe path in archive: {name}")
            if m.issym():
                target = m.linkname
                if not target:
                    raise Error(f"unsafe path in archive: {rel}")
                if not target.startswith("/"):
                    try:
                        check_member(posixpath.normpath(posixpath.join(posixpath.dirname(rel), target)))
                        if not (root / rel).parent.joinpath(target).resolve().is_relative_to(root):
                            raise Error
                    except (Error, OSError, RuntimeError, ValueError):
                        raise Error(f"unsafe path in archive: {rel}") from None
                # Absolute links are left alone: kmod's archive links to
                # /usr/share/automake, which is inside the build root.
                links.append((rel, target))
                entries.append((rel, "l"))
            elif m.islnk():
                target = m.linkname
                tparts = [p for p in target.split("/") if p not in ("", ".")]
                try:
                    if ".." in target.split("/") or not tparts:
                        raise Error
                    check_member(target)
                    if not root.joinpath(*tparts).resolve().is_relative_to(root):
                        raise Error
                except (Error, OSError, RuntimeError, ValueError):
                    raise Error(f"unsafe path in archive: {rel}") from None
                hardlinks.append((rel, "/".join(tparts)))
                entries.append((rel, "h"))
            elif m.isfile() or m.isdir():
                entries.append((rel, "d" if m.isdir() else "f"))
            else:
                raise Error(f"unsupported member type in archive: {name}")
    except Error:
        raise
    except (tarfile.TarError, EOFError, OSError, ValueError, zlib.error, lzma.LZMAError) as e:
        raise Error(f"cannot unpack {archive.name}: {e}") from None
    symlinks = {rel for rel, kind in entries if kind == "l"}
    counts = collections.Counter(rel for rel, kind in entries if kind == "l")
    for rel, count in counts.items():
        if count > 1:
            raise Error(f"unsafe path in archive: {rel}")
    for rel, kind in entries:
        parts = rel.split("/")
        end = len(parts) if kind == "l" else len(parts) + 1
        if any("/".join(parts[:i]) in symlinks for i in range(1, end)):
            raise Error(f"unsafe path in archive: {rel}")
    for rel, target in hardlinks:
        tparts = target.split("/")
        if any("/".join(tparts[:i]) in symlinks for i in range(1, len(tparts) + 1)):
            raise Error(f"unsafe path in archive: {rel}")
    return links


def _tar_members(archive):
    with open(archive, "rb") as f:
        magic = f.read(4)
    if magic == b"\x28\xb5\x2f\xfd":  # Zstandard, not supported by Python 3.12 tarfile
        p = subprocess.Popen(["zstd", "-dcq", "--", str(archive)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            with tarfile.open(fileobj=p.stdout, mode="r|") as t:
                yield from t
        finally:
            p.stdout.close()
            err = p.stderr.read().decode(errors="replace").strip()
            p.stderr.close()
            rc = p.wait()
        if rc:
            raise Error(f"cannot unpack {archive.name}: {err or 'zstd failed'}")
    else:
        with tarfile.open(archive, "r:*") as t:
            yield from t


def extract(archive, dest):
    """Unpack an upstream archive; True if it was one."""
    n = archive.name
    if n.endswith(".zip"):
        root = Path(dest).resolve()
        links = []
        with zipfile.ZipFile(archive) as z:
            for i in z.infolist():
                check_member(i.filename)
                parts = Path(i.filename).parts
                # ZipFile silently strips parent components, which changes
                # where a checked member (and any relative link) is placed.
                if not parts or ".." in parts:
                    raise Error(f"unsafe path in archive: {i.filename}")
                member = root
                for part in parts:
                    member /= part
                    # Other archives may already have populated the source
                    # tree. Never write through an existing symbolic link.
                    if member.is_symlink():
                        raise Error(f"unsafe path in archive: {i.filename}")
                mode = i.external_attr >> 16
                if stat.S_ISLNK(mode):
                    target = z.read(i).decode()
                    check_zip_link(root, member, target)
                    links.append((member, target))
                out = z.extract(i, root)
                if stat.S_ISLNK(mode):
                    os.unlink(out)
                    os.symlink(target, out)
                elif mode & 0o777 and not i.is_dir():
                    os.chmod(out, mode & 0o777)
        # A forward link can resolve differently after later entries exist.
        for member, target in links:
            check_zip_link(root, member, target)
        return True
    if not re.search(r"\.(tar(\.[a-z0-9]+)?|tgz|tbz2?|txz|tzst|crate)$", n):
        return False
    links = check_tar(archive, dest)
    cmd = ["tar", "-x", "--no-same-owner", "--no-same-permissions", "-C", str(dest), "-f", str(archive)]
    if n.endswith(".crate"):
        cmd.insert(1, "-z")
    r = subprocess.run(cmd, capture_output=True, text=True, umask=0o022)
    if r.returncode:
        raise Error(f"cannot unpack {n}: {r.stderr.strip()}")
    # An earlier link can change what a later relative link points to.
    root = Path(dest).resolve()
    for rel, target in links:
        if target.startswith("/"):
            continue
        p = root / rel
        try:
            safe = p.is_symlink() and p.resolve().is_relative_to(root)
        except (OSError, RuntimeError, ValueError):
            safe = False
        if not safe:
            p.unlink(missing_ok=True)
            raise Error(f"unsafe path in archive: {rel}")
    return True


# --- repository index -----------------------------------------------------------

def parse_info(text):
    info = {}
    for line in text.splitlines():
        k, sep, v = line.partition(" = ")
        if sep:
            info.setdefault(k, []).append(v)
    return info


def read_meta(qpk, member, archive=None):
    """The text of .PKGINFO or .FILES, without unpacking the rest of the package."""
    if archive is None:
        with open_archive(qpk) as archive:
            return read_meta(qpk, member, archive)
    archive.seek(0)
    p = subprocess.Popen(["zstd", "-dcq"], stdin=archive, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    try:
        with tarfile.open(fileobj=p.stdout, mode="r|") as t:
            for want in (".PKGINFO", ".FILES"):
                m = t.next()
                if m is None or m.name != want:
                    raise Error(f"{qpk}: {want} is not where it belongs")
                if want == member:
                    return t.extractfile(m).read().decode()
    except tarfile.TarError as e:
        raise Error(f"{qpk}: {e}") from None
    finally:
        p.stdout.close()
        p.wait()


def read_pkginfo(qpk):
    return read_meta(qpk, ".PKGINFO")


class PackageNames:
    """Resolve a dependency to its recipe (build plan) or package (repository)."""

    def __init__(self):
        self.packages = {}
        self.providers = {}

    def add(self, name, version, provides, owner):
        if name in self.packages:
            raise Error(f"{owner}: duplicate package {name} (already in {self.packages[name][1]})")
        self.packages[name] = version, owner
        for value in provides:
            m = DEP_RE.fullmatch(value)
            if not m:
                raise Error(f"{name}: bad provide {value!r}")
            self.providers.setdefault(m[1], []).append((name, m[3] if m[2] == "=" else None))

    def add_recipe(self, recipe):
        self.add(recipe.name, recipe.fullversion, recipe.vars["provides"], recipe.name)
        for sub in recipe.subpackages:
            self.add(sub, recipe.fullversion, recipe.sub("provides", sub) or [], recipe.name)

    def find(self, dep):
        m = DEP_RE.fullmatch(dep)
        if not m:
            raise Error(f"bad dependency {dep!r}")
        name, op, ver = m.groups()
        if name in self.packages:
            have, owner = self.packages[name]
            if not op or vercmp_op(have, op, ver):
                return owner
        # A bare provide satisfies only an unversioned request. Compare the
        # declared version, not that of the package supplying the capability.
        possible = [n for n, v in self.providers.get(name, ())
                    if not op or (v is not None and vercmp_op(v, op, ver))]
        if possible:
            return self.packages[min(possible)][1]
        return None


class Index(PackageNames):
    """The packages in build/repo, by name."""

    def __init__(self, path=None):
        super().__init__()
        self.pkgs = {}
        path = path or REPO / DB
        self.directory = path.parent
        if path.exists():
            for block in path.read_text().split("\n\n"):
                info = parse_info(block)
                if "name" in info:
                    self.pkgs[info["name"][0]] = info
        for n, i in self.pkgs.items():
            if not i.get("version"):
                raise Error(f"{path}: {n} has no version")
            self.add(n, i["version"][0], i.get("provide", []), n)

    def closure(self, deps, skip=()):
        """(names in dependency-first order, [(missing, wanted by or None)])

        Stop traversal at package names in skip.
        """
        seen, order, missing = set(), [], []

        def visit(dep, by):
            n = self.find(dep)
            if n is None:
                missing.append((dep, by))
                return
            if n in seen or n in skip:
                return
            seen.add(n)
            for d in self.pkgs[n].get("depend", []):
                visit(d, n)
            order.append(n)
        for d in deps:
            visit(d, None)
        return order, missing


def vercmp(a, b):
    """Same algorithm as src/quarry/version.c."""
    def split(v):
        v, _, rel = v.partition("-")
        return v, rel

    def cmp_part(a, b):
        while True:
            a, b = a.lstrip("._+"), b.lstrip("._+")
            if a.startswith("~") or b.startswith("~"):
                if not a.startswith("~"):
                    return 1
                if not b.startswith("~"):
                    return -1
                a, b = a[1:], b[1:]
                continue
            if not a or not b:
                break
            pat = r"\d+" if a[0].isdigit() else r"[A-Za-z]+"
            x, y = re.match(pat, a), re.match(pat, b)
            if not x:
                return 0
            if not y:  # a number is newer than letters: 1.0.1 > 1.0rc
                return 1 if a[0].isdigit() else -1
            p, q = x[0], y[0]
            a, b = a[len(p):], b[len(q):]
            if p[0].isdigit():
                p, q = int(p), int(q)
            if p != q:
                return 1 if p > q else -1
        if not a and not b:
            return 0
        # 1.0 vs 1.0rc1: trailing letters are a pre-release only for known words
        rest, sign = (a, 1) if a else (b, -1)
        if re.match(r"(alpha|beta|pre|rc|dev)", rest):
            return -sign
        return sign
    va, ra = split(a)
    vb, rb = split(b)
    c = cmp_part(va, vb)
    if c == 0 and ra and rb:
        c = cmp_part(ra, rb)
    return c


def vercmp_op(have, op, want):
    c = vercmp(have, want)
    return {"=": c == 0, ">=": c >= 0, "<=": c <= 0, ">": c > 0, "<": c < 0}[op]


SEEDED = ".seed-built"


def seed_built():
    """Recipes whose packages in build/repo were compiled by the stage1 seed, oldest first."""
    f = REPO / SEEDED
    return f.read_text().split() if f.exists() else []


def host_quarry():
    q = BUILD / "host/bin/quarry"
    return q if q.exists() else None


def signing_key():
    """The repository signing key pair, generated on first use."""
    sec, pub = KEYS / "andesite.sec", KEYS / "andesite.pub"
    q = host_quarry()
    if q and not sec.exists():
        KEYS.mkdir(exist_ok=True)
        if pub.exists() and not os.environ.get("ANDESITE_NEW_KEY"):
            # Someone else's checkout: never silently replace the committed key.
            raise Error(f"{pub} exists but its secret key does not. Put the secret key in place, or set\n"
                        "  ANDESITE_NEW_KEY=1 to generate your own pair (packages/quarry then ships your public key).")
        subprocess.run([str(q), "keygen", str(sec), str(pub)], check=True)
        say(f"generated a signing key: {sec}")
    return sec


def index_header(head, changed):
    """Keep unchanged indexes stable and advance even within one clock tick."""
    previous = 0
    if head.startswith("serial = "):
        match = re.fullmatch(r"serial = 0*([0-9]{1,20})", head)
        if not match or int(match[1]) >= 1 << 64:
            raise Error("invalid repository index serial")
        if not changed:
            return head
        previous = int(match[1])
    # Quarry stores an unsigned 64-bit serial and rejects older indexes.
    serial = max(int(time.time()), previous + 1)
    if serial >= 1 << 64:
        raise Error("repository index serial exhausted")
    return f"serial = {serial}"


def archive_stamp(st):
    return [st.st_size, st.st_mtime_ns, st.st_ino, st.st_ctime_ns]


def update_index(repo=None, published=None):
    """Bring andesite.db up to date with the packages present, and sign it.

    A builder supplies the filenames it just published. Other known archives
    must retain their expected checksum even after cache restoration.
    """
    repo = repo or REPO
    db = repo / DB
    old = {}
    if db.exists():
        for i in Index(db).pkgs.values():
            old[i["file"][0]] = i
    cache_f = repo / ".cache.json"
    try:
        stamps = json.loads(cache_f.read_text())
    except (OSError, ValueError):
        stamps = {}
    blocks, new_stamps = {}, {}
    for q in sorted(repo.glob("*.qpk")):
        st = q.stat()
        # The repository lock is held here. Do not try hashing a pipe or
        # device mistakenly named as an archive, which may block indefinitely.
        if not stat.S_ISREG(st.st_mode):
            raise Error(f"{q}: not a regular file")
        # Size and mtime are insufficient after an atomic replacement that
        # restores the old mtime. Inode and ctime make the metadata cache
        # invalidate on normal replacements without hashing every package.
        stamp = archive_stamp(st)
        was, text = stamps.get(q.name, [None, None]) if q.name in old else (None, None)
        if was != stamp:
            with open_archive(q) as archive:
                if archive_stamp(os.fstat(archive.fileno())) != stamp:
                    raise Error(f"{q.name}: archive changed while indexing")
                checksum = hashlib.file_digest(archive, "sha256").hexdigest()
                digest = f"sha256 = {checksum}\n"
                # A damaged cached archive may also have a different size or mtime.
                # Only the files just published by the builder are intentional
                # replacements. Preserve the expected checksum of other known
                # files, without trying to read metadata from the damaged archive.
                if published is not None:
                    damaged = q.name not in published and q.name in old and old[q.name].get("sha256") != [checksum]
                else:
                    damaged = was and was[:2] == stamp[:2] and digest not in text
                if damaged:
                    warn(f"{q.name} is damaged: its content changed since it was built")
                    text = "".join(f"{k} = {v}\n" for k, values in old[q.name].items() for v in values)
                else:
                    text = read_meta(q, ".PKGINFO", archive).strip() + f"\nfile = {q.name}\ncsize = {st.st_size}\n{digest}"
                try:
                    if archive_stamp(q.stat()) != stamp or archive_stamp(os.fstat(archive.fileno())) != stamp:
                        raise Error(f"{q.name}: archive changed while indexing")
                except OSError as e:
                    raise Error(f"cannot read {q}: {e}") from None
            if damaged:
                stamp = was
        name, ver = (parse_info(text)[k][0] for k in ("name", "version"))
        if name in blocks and vercmp(blocks[name][0], ver) >= 0:
            continue
        blocks[name] = (ver, text)
        new_stamps[q.name] = [stamp, text]
    body = "\n".join(blocks[n][1] for n in sorted(blocks))
    head, _, was = db.read_text().partition("\n\n") if db.exists() else ("", "", "")
    serial = index_header(head, was != body)
    data = f"{serial}\n\n{body}".encode()
    sig = repo / (DB + ".sig")
    # ANDESITE_UNSIGNED: machines that only build packages need not have the secret key.
    key = signing_key() if host_quarry() and not os.environ.get("ANDESITE_UNSIGNED") else None
    if key:
        fd, tmp = tempfile.mkstemp(dir=repo, prefix=".tmp.")
        os.write(fd, data)
        os.close(fd)
        os.chmod(tmp, 0o644)
        subprocess.run([str(host_quarry()), "sign", str(key), tmp, tmp + ".sig"], check=True)
        os.rename(tmp + ".sig", sig)
        os.rename(tmp, db)
    else:
        write_atomic(db, data)
        sig.unlink(missing_ok=True)
    write_atomic(cache_f, json.dumps(new_stamps).encode())
    return len(blocks), bool(key)


# --- ELF -------------------------------------------------------------------------

def elf_info(path):
    """dict(type, needed, soname, interp, static) for an ELF file, or None."""
    try:
        with open(path, "rb") as f:
            head = f.read(64)
            if head[:4] != b"\x7fELF":
                return None
            if len(head) < 64 or head[4] != 2 or head[5] != 1:
                return {"type": "other", "needed": [], "soname": None, "dynamic": False, "runpath": ""}
            etype, machine = struct.unpack_from("<HH", head, 16)
            phoff = struct.unpack_from("<Q", head, 32)[0]
            phentsize, phnum = struct.unpack_from("<HH", head, 54)
            info = {"type": {1: "rel", 2: "exec", 3: "dyn"}.get(etype, "other"), "machine": machine,
                    "needed": [], "soname": None, "dynamic": False, "interp": False, "runpath": ""}
            if etype == 1 or not phnum:
                return info
            f.seek(phoff)
            ph = f.read(phentsize * phnum)
            loads, dyn = [], None
            for i in range(phnum):
                t, _, off, vaddr, _, filesz = struct.unpack_from("<IIQQQQ", ph, i * phentsize)
                if t == 1:
                    loads.append((vaddr, off, filesz))
                elif t == 2:
                    dyn = (off, filesz)
                elif t == 3:
                    info["interp"] = True
            if not dyn:
                return info
            info["dynamic"] = True
            f.seek(dyn[0])
            d = f.read(dyn[1])
            tags = [struct.unpack_from("<QQ", d, i) for i in range(0, len(d) - 15, 16)]
            strtab = next((v for t, v in tags if t == 5), None)
            size = next((v for t, v in tags if t == 10), 0)
            if strtab is None:
                return info
            for vaddr, off, filesz in loads:
                if vaddr <= strtab < vaddr + filesz:
                    f.seek(off + strtab - vaddr)
                    strs = f.read(size)
                    break
            else:
                return info

            def s(o):
                return strs[o:strs.index(b"\0", o)].decode(errors="replace")
            for t, v in tags:
                if t == 0:
                    break
                if t == 1:
                    info["needed"].append(s(v))
                elif t == 14:
                    info["soname"] = s(v)
                elif t in (15, 29):
                    info["runpath"] = s(v)
            return info
    except (OSError, struct.error, ValueError):
        return None


# --- chroot ------------------------------------------------------------------------

libc = ctypes.CDLL(None, use_errno=True)
MS_RDONLY, MS_NOSUID, MS_NODEV, MS_NOEXEC, MS_REMOUNT, MS_BIND = 1, 2, 4, 8, 32, 4096


def mount(src, dst, fstype=None, flags=0, data=None):
    def b(x):
        return None if x is None else str(x).encode()
    if libc.mount(b(src), b(dst), b(fstype), ctypes.c_ulong(flags), b(data)):
        e = ctypes.get_errno()
        raise Error(f"mount {src} on {dst}: {os.strerror(e)}")


def overlay_options(lower, writable):
    """The old mount API has a page-sized limit for all layer paths together."""
    if any(c in str(p) for p in [*lower, writable] for c in (",", ":", "\\")):
        raise Error("overlay paths cannot contain commas, colons or backslashes")
    opts = f"lowerdir={':'.join(lower)},upperdir={writable}/upper,workdir={writable}/ovl"
    if len(os.fsencode(opts)) >= os.sysconf("SC_PAGE_SIZE"):
        raise Error("too many dependency layers for one overlay mount")
    return opts


def enter_main(cfg_file):
    """Runs as PID 1 of the new namespaces: assemble the root and run the driver."""
    cfg = json.loads(Path(cfg_file).read_text())
    w = Path(cfg["work"])
    root = w / "root"
    writable = Path(cfg["writable"])
    shutil.rmtree(writable / "ovl", ignore_errors=True)
    for d in (root, writable / "upper", writable / "ovl"):
        d.mkdir(exist_ok=True)
    # Relative lower paths keep the option string under the kernel's one page limit.
    os.chdir(LAYERS)
    mount("overlay", root, "overlay", 0, overlay_options(cfg["lower"], writable))
    for d in ("proc", "sys", "dev", "tmp", "run", "build", "etc", "usr/bin", "usr/lib", "var/tmp", "root"):
        (root / d).mkdir(parents=True, exist_ok=True)
    for link, target in MERGED:
        p = root / link
        if not p.is_symlink() and not p.exists():
            p.symlink_to(os.path.relpath(target, os.path.dirname(link) or "."))
    for f, text in (("etc/passwd", "root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/:/bin/false\n"),
                    ("etc/group", "root:x:0:\ntty:x:5:\nnobody:x:65534:\n"),
                    ("etc/hosts", "127.0.0.1 localhost\n::1 localhost\n"),
                    ("etc/resolv.conf", "")):
        if not (root / f).exists():
            (root / f).write_text(text)
    os.chmod(root / "tmp", 0o1777)
    mount("proc", root / "proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC)
    mount("tmpfs", root / "dev", "tmpfs", MS_NOSUID, "mode=755")
    dev = root / "dev"
    for n in ("null", "zero", "full", "random", "urandom", "tty"):
        (dev / n).touch()
        mount(f"/dev/{n}", dev / n, None, MS_BIND)
    for d in ("pts", "shm"):
        (dev / d).mkdir()
    mount("devpts", dev / "pts", "devpts", MS_NOSUID | MS_NOEXEC, "newinstance,ptmxmode=0666,mode=620,gid=5")
    mount("tmpfs", dev / "shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777")
    for n, t in (("ptmx", "pts/ptmx"), ("fd", "/proc/self/fd"), ("stdin", "fd/0"),
                 ("stdout", "fd/1"), ("stderr", "fd/2")):
        (dev / n).symlink_to(t)
    for n in ("src", "pkg", "subpkg", "meta"):
        (root / "build" / n).mkdir(exist_ok=True)
        mount(w / n, root / "build" / n, None, MS_BIND)
    (root / "build/recipe").mkdir(exist_ok=True)
    mount(cfg["recipe"], root / "build/recipe", None, MS_BIND)
    mount("none", root / "build/recipe", None, MS_BIND | MS_REMOUNT | MS_RDONLY)
    if not cfg["net"]:
        with contextlib.suppress(OSError):  # loopback up, for test suites
            import socket
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            fcntl.ioctl(s, 0x8914, struct.pack("16sh22x", b"lo", 0x1 | 0x40))
    elif os.path.exists("/etc/resolv.conf"):
        shutil.copy("/etc/resolv.conf", root / "etc/resolv.conf")
    with contextlib.suppress(OSError):
        subprocess.run(["hostname", "andesite-build"], stderr=subprocess.DEVNULL)
    os.chroot(root)
    os.chdir("/")
    os.umask(0o022)
    if not os.path.exists("/usr/bin/bash") and not os.path.exists("/bin/bash"):
        raise Error("the build root has no bash")
    # A child rather than exec: PID 1 must reap whatever daemons a build leaves.
    pid = os.fork()
    if pid == 0:
        try:
            os.execvpe("bash", cfg["cmd"], cfg["env"])
        except OSError as e:
            print(f"cannot start bash in the build root: {e}", file=sys.stderr)
            os._exit(127)
    while True:
        p, status = os.wait()
        if p == pid:
            os._exit(os.waitstatus_to_exitcode(status) & 0xff)


def layer_for(info):
    """Unpack a package once into the layer cache; returns the layer's directory name."""
    lid = info["sha256"][0][:10]
    d = LAYERS / lid
    archive = REPO / info["file"][0]
    with lock("layer." + lid):
        if not d.exists():
            try:
                st = archive.stat()
                verified = (stat.S_ISREG(st.st_mode) and
                            info.get("csize") == [str(st.st_size)] and
                            info.get("sha256") == [sha256_file(archive)])
            except OSError as e:
                raise Error(f"cannot read {archive.name}: {e}")
            if not verified:
                raise Error(f"{archive.name} is damaged: its content changed since it was built")
            tmp = LAYERS / f".{lid}.{os.getpid()}"
            shutil.rmtree(tmp, ignore_errors=True)
            tmp.mkdir()
            r = subprocess.run(["tar", "-x", "-p", "--numeric-owner", "-I", "zstd -dq", "-C", str(tmp),
                                "-f", str(archive)], capture_output=True, text=True)
            if r.returncode:
                shutil.rmtree(tmp, ignore_errors=True)
                raise Error(f"cannot unpack {archive.name}: {r.stderr.strip()}")
            tmp.chmod(0o755)
            tmp.rename(d)
    # Collection tracks current repository digests and use locks, not age.
    return lid


def collect_layers():
    """Drop cached layers of packages no longer in the repository and not in use."""
    keep = {i["sha256"][0][:10] for i in Index().pkgs.values()}
    for d in LAYERS.iterdir():
        if d.name in keep or d.name.startswith("."):
            continue
        with open(LOCKS / ("use." + d.name), "a") as f:
            try:
                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                continue
            shutil.rmtree(d, ignore_errors=True)


# --- building -----------------------------------------------------------------------

def desktop_apps(tree):
    """Graphical applications of a package: id, name, summary, categories and icon, separated by tabs."""
    out = []
    for f in sorted((tree / "usr/share/applications").glob("*.desktop")):
        keys, section = {}, ""
        for line in f.read_text(errors="replace").splitlines():
            if line.startswith("["):
                section = line.strip()
            elif section == "[Desktop Entry]" and "=" in line and not line.startswith("#"):
                k, _, v = line.partition("=")
                keys.setdefault(k.strip(), v.strip().replace("\t", " "))
        if keys.get("Type") != "Application" or "true" in (keys.get("NoDisplay"), keys.get("Hidden")) or not keys.get("Name"):
            continue
        out.append("\t".join([f.name, keys["Name"], keys.get("Comment", ""), keys.get("Categories", "").strip(";"), keys.get("Icon", "")]))
    return out


def package_file(name, version, arch):
    """Only characters that every web server and release page leaves alone; the index has the real name."""
    return re.sub(r"[^A-Za-z0-9._-]", "_", f"{name}-{version}.{arch}.qpk")


APP_ICONS = "andesite-app-icons"


def build_app_icons():
    """Package the icons of all applications, so that the Software app can show those not installed.

    There is no recipe: the contents come from the other packages. Call with the "repo" lock held.
    """
    index = Index()
    with tempfile.TemporaryDirectory(dir=WORK) as tmp:
        tree = Path(tmp) / "pkg"
        dest = tree / "usr/share/andesite/app-icons"
        dest.mkdir(parents=True)
        tree.chmod(0o755)
        digest = hashlib.sha256()
        for name, info in sorted(index.pkgs.items()):
            for app in info.get("app", []):
                f = app.split("\t")
                if len(f) != 5 or not f[4] or "/" in f[0]:
                    continue
                best = None
                for q in [info] + [i for i in index.pkgs.values() if i.get("base") == info.get("base") and i is not info]:
                    for line in read_meta(REPO / q["file"][0], ".FILES").splitlines():
                        c = line.split("\t")
                        p = c[4]
                        if c[0] != "f" or os.path.splitext(os.path.basename(p))[0] != f[4] or not p.endswith((".svg", ".png")) or \
                                not p.startswith(("usr/share/icons/hicolor/", "usr/share/pixmaps/")):
                            continue
                        m = re.search(r"/(\d+)x\d+/", p)
                        rank = 1000 if "/scalable/" in p else int(m[1]) if m and int(m[1]) <= 256 else 1
                        if not best or rank > best[0]:
                            best = (rank, q["file"][0], p, c[3])
                    if best:
                        break
                if not best:
                    warn(f"{name}: no icon {f[4]} for {f[0]}")
                    continue
                out = dest / (f[0].removesuffix(".desktop") + os.path.splitext(best[2])[1])
                r = subprocess.run(["tar", "-I", "zstd -dq", "-xOf", str(REPO / best[1]), best[2]], capture_output=True, check=True)
                out.write_bytes(r.stdout)
                out.chmod(0o644)
                digest.update(f"{out.name} {best[3]}\n".encode())
        old = index.pkgs.get(APP_ICONS)
        if not any(dest.iterdir()) or old and old["recipehash"][0] == digest.hexdigest():
            return False
        release = int(old["version"][0].rpartition("-")[2]) + 1 if old else 1
        lists = ("depends", "provides", "conflicts", "replaces", "conffiles")
        b = Builder.__new__(Builder)
        b.r = types.SimpleNamespace(
            name=APP_ICONS, fullversion=f"1.0-{release}", summary="Icons of all applications in the repository", dir=PACKAGES / APP_ICONS,
            url="https://github.com/metecode67/andesite-linux", license="various, see the packages", vars={k: [] for k in lists}, depends=[])
        b.conf, b.index, b.closure, b.recipe_hash = distro_conf(), index, [], digest.hexdigest()
        b.epoch, b.verbose, b.logf = int(b.conf["SOURCE_DATE_EPOCH"]), False, io.StringIO()
        _, out = b.pack(APP_ICONS, tree, {APP_ICONS: {"provides": set(), "needs": set()}})
        if old:
            (REPO / old["file"][0]).unlink(missing_ok=True)
        out.rename(REPO / package_file(APP_ICONS, b.r.fullversion, b.conf["DISTRO_ARCH"]))
        return True


class Builder:
    def __init__(self, recipe, keep=False, shell=False, check=False, seed=False, verbose=False,
                 ignore_missing=False, jobs=4, load=6):
        self.r = recipe
        self.keep, self.shell, self.check = keep, shell, check
        self.seed, self.verbose, self.ignore_missing = seed, verbose, ignore_missing
        self.jobs, self.load = jobs, load
        self.conf = distro_conf()
        self.epoch = int(self.conf["SOURCE_DATE_EPOCH"])
        self.use_locks = []

    def log(self, msg):
        self.logf.write(f"==> {msg}\n")
        self.logf.flush()
        if self.verbose:
            print(f"==> {msg}", flush=True)

    def warn(self, msg):
        warn(f"{self.r.name}: {msg}")
        self.logf.write(f"warning: {msg}\n")
        self.logf.flush()

    def build(self):
        r = self.r
        make_dirs()
        started = time.time()
        self.logf = open(LOGS / f"{r.name}.log", "w", errors="replace")
        self.w = Path(tempfile.mkdtemp(prefix=f"{r.name}.", dir=WORK))
        self.writable = self.w
        self.w.chmod(0o755)
        for d in ("src", "pkg", "subpkg", "meta"):
            (self.w / d).mkdir()
        for p in r.subpackages:
            (self.w / "subpkg" / p).mkdir()
        ok = False
        try:
            self.recipe_hash = r.hash
            self.log(f"{r.name} {r.fullversion}, recipe {self.recipe_hash[:12]}")
            self.index = Index()
            if r.is_meta:
                # No build root or seed compiler is involved in a metapackage.
                self.clean = True
                self.closure = []
            else:
                # On a nested overlay, put only the writable layer on a
                # separate filesystem. Keep it across the build and strip runs.
                parent = os.environ.get("ANDESITE_OVERLAY_WORK")
                if parent:
                    try:
                        self.writable = Path(tempfile.mkdtemp(prefix=f"{r.name}.", dir=Path(parent).resolve()))
                    except OSError as e:
                        raise Error(f"cannot create overlay in {parent}: {e.strerror}") from None
                self.prepare_sources()
                self.prepare_root()
                if self.shell:
                    return self.run(["bash", "-i"], interactive=True)
                self.run(["bash", "/build/meta/driver.sh"])
            files = self.finish()
            ok = True
            size = sum(f.stat().st_size for f in files)
            say(f"{r.name} {r.fullversion}: built {len(files)} package(s), "
                f"{size / 1048576:.1f} MiB, in {time.time() - started:.0f}s")
            self.log("done")
            return 0
        finally:
            for f in self.use_locks:
                f.close()
            if self.keep and not ok:
                say(f"work directory kept: {self.w}")
            elif self.keep:
                say(f"work directory: {self.w}")
            else:
                shutil.rmtree(self.w, ignore_errors=True)
            if self.writable != self.w:
                if self.keep:
                    say(f"overlay directory: {self.writable}")
                else:
                    shutil.rmtree(self.writable, ignore_errors=True)
            self.logf.close()

    def prepare_sources(self):
        r, src = self.r, self.w / "src"
        self.srcdir, first = ".", True
        for path, sha in fetch(r):
            if path.is_dir():
                shutil.copytree(path, src / path.name, symlinks=True)
                if first:
                    self.srcdir, first = path.name, False
                continue
            before = set(os.listdir(src))
            if sha is None or not extract(path, src):
                (src / path.name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(path, src / path.name)
                continue
            if first:
                new = set(os.listdir(src)) - before
                if len(new) == 1 and (src / next(iter(new))).is_dir():
                    self.srcdir = next(iter(new))
                first = False
        for p in sorted(r.dir.glob("*.patch")):
            self.log(f"applying {p.name}")
            x = subprocess.run(["patch", "-p1", "-N", "--no-backup-if-mismatch", "-i", str(p)], cwd=src / self.srcdir,
                               stdout=self.logf, stderr=subprocess.STDOUT)
            if x.returncode:
                raise Error(f"{r.name}: {p.name} does not apply (see {self.logf.name})")

    def prepare_root(self):
        # Source downloads may take a while and other builds may publish in
        # the meantime. Snapshot the current index with the archives fixed in
        # place; the same lock also excludes layer collection until each
        # dependency has its own use lock. Release it before running the build.
        with lock("repo", shared=True):
            self.index = Index()
            self.prepare_locked_root()

    def prepare_locked_root(self):
        r, idx = self.r, self.index
        base, base_missing = idx.closure(["base-devel"])
        clean = not self.seed and not base_missing
        own = set([r.name] + r.subpackages)
        # A package's own subpackages in depends are satisfied by this very build.
        deps = [d for d in r.depends + r.makedepends if DEP_RE.match(d) and DEP_RE.match(d)[1] not in own]
        self.closure, missing = idx.closure(deps)
        fatal = []
        for dep, by in missing:
            if by is None and not self.ignore_missing:
                fatal.append(dep)
            elif by not in own and DEP_RE.match(dep)[1] not in own:
                self.warn(f"{dep} is not in the repository" + (f" (needed by {by})" if by else ""))
        if fatal:
            raise Error(f"{r.name}: not in build/repo: {' '.join(fatal)}\n"
                        "  build them first (tools/buildall does it in order), or pass --ignore-missing")
        names = self.closure + ([n for n in base if n not in self.closure] if clean else [])
        if not clean and not (STAGE1 / "usr/bin/bash").exists() and not (STAGE1 / "bin/bash").exists():
            raise Error("no build root: build/stage1 has no bash and base-devel is not fully packaged "
                        "(run: make bootstrap)")
        lower = []
        for n in names:
            lid = layer_for(idx.pkgs[n])
            f = open(LOCKS / ("use." + lid), "a")
            fcntl.flock(f, fcntl.LOCK_SH)
            self.use_locks.append(f)
            lower.append(lid)
        if not clean:
            lower.append(str(STAGE1))
        else:
            (LAYERS / ".empty").mkdir(exist_ok=True)
            lower.append(".empty")
        self._lower = lower
        self.log(f"root: {'packages only' if clean else 'stage1 seed'} + {' '.join(names) or 'nothing'}")
        self.clean = clean
        # Install scripts of the dependencies (caches and the like) run before the build.
        scripts = []
        for n in names:
            inst = LAYERS / idx.pkgs[n]["sha256"][0][:10] / ".INSTALL"
            if inst.exists():
                shutil.copy(inst, self.w / "meta" / f"install.{n}")
                scripts.append(n)
        jobs = 1 if "noparallel" in r.options else self.jobs
        c = self.conf
        self.env = {
            "PATH": "/usr/bin:/bin", "HOME": "/root", "SHELL": "/bin/bash", "TERM": os.environ.get("TERM", "dumb"),
            "LC_ALL": "C.UTF-8", "TZ": "UTC", "CFLAGS": c["ANDESITE_CFLAGS"], "CXXFLAGS": c["ANDESITE_CFLAGS"],
            "LDFLAGS": c["ANDESITE_LDFLAGS"], "MAKEFLAGS": f"-j{jobs}" + (f" -l{self.load}" if jobs > 1 else ""),
            "SOURCE_DATE_EPOCH": c["SOURCE_DATE_EPOCH"], "JOBS": str(jobs), "TARGET": c["DISTRO_TARGET"],
            # Autoconf's config.guess would say x86_64-pc-linux-musl.
            "build_alias": c["DISTRO_TARGET"],
            "SRC": "/build/src", "PKG": "/build/pkg", "RECIPE": "/build/recipe",
            "FORCE_UNSAFE_CONFIGURE": "1", "PYTHONDONTWRITEBYTECODE": "1", "PYTHONHASHSEED": "0",
            "CARGO_BUILD_JOBS": str(jobs), "CMAKE_BUILD_PARALLEL_LEVEL": str(jobs), "NINJAFLAGS": f"-j{jobs}",
        }
        shutil.copy(TOP / "distro.conf", self.w / "meta/distro.conf")
        q = shlex.quote
        runs = "\n".join(f"install_script {q(n)} {q(idx.pkgs[n]['version'][0])}" for n in scripts)
        subs = "\n".join(
            f"SUBPKG=/build/subpkg/{p} phase package_{re.sub(r'[-.+]', '_', p)}" for p in r.subpackages)
        check = "phase check" if self.check and r.has("check") and "nocheck" not in r.options else ""
        (self.w / "meta/driver.sh").write_text(_DRIVER.format(
            runs=runs, srcdir=q(self.srcdir), prepare="phase prepare" if r.has("prepare") else "",
            build="phase build" if r.has("build") else "", check=check, subs=subs))

    def run(self, cmd, interactive=False):
        cfg = {"work": str(self.w), "lower": self._lower, "recipe": str(self.r.dir), "net": "net" in self.r.options,
               "cmd": cmd, "env": self.env, "writable": str(self.writable)}
        (self.w / "enter.json").write_text(json.dumps(cfg))
        ns = ["unshare", "--mount", "--pid", "--ipc", "--uts", "--fork", "--kill-child=KILL",
              "--propagation", "private"]
        if not cfg["net"]:
            ns.append("--net")
        argv = ["nice", "-n", "10"] + ns + [sys.executable, "-B", str(Path(__file__).resolve()),
                                            "--enter", str(self.w / "enter.json")]
        if interactive:
            say("build root shell; sources in /build/src, run phases with: bash /build/meta/driver.sh")
            return subprocess.run(argv).returncode
        p = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stderr=subprocess.STDOUT,
                             stdout=subprocess.PIPE if self.verbose else self.logf)
        try:
            if self.verbose:
                for line in p.stdout:
                    s = line.decode(errors="replace")
                    self.logf.write(s)
                    sys.stdout.write(s)
                    sys.stdout.flush()
            rc = p.wait()
        except BaseException:
            p.kill()
            p.wait()
            raise
        self.logf.flush()
        if rc:
            tail = ""
            if not self.verbose:
                with open(self.logf.name, errors="replace") as log:
                    lines = collections.deque(log, maxlen=40)
                tail = "\n".join("  | " + x.rstrip()[:300] for x in lines) + "\n"
            raise Error(f"{self.r.name}: build failed (exit {rc})\n{tail}  full log: {self.logf.name}"
                        + ("" if self.keep else "\n  use --keep to keep the tree, --shell for a shell in the build root"))
        return 0

    # -- after the build -----------------------------------------------------------

    def finish(self):
        r = self.r
        trees = {r.name: self.w / "pkg"}
        for p in r.subpackages:
            trees[p] = self.w / "subpkg" / p
        elfs = []
        for name, t in trees.items():
            self.tidy(name, t)
            if not r.is_meta and not any(t.iterdir()):
                raise Error(f"{name}: package is empty")
        if not r.is_meta:
            self.licenses(trees[r.name])
            for name, t in trees.items():
                elfs += self.scan(name, t)
            if "nostrip" not in r.options:
                self.strip([p for _, p, _ in elfs])
        made = {n: {"provides": set(), "needs": set()} for n in trees}
        for name, p, info in elfs:
            if info["type"] in ("dyn",) and (info["soname"] or ".so" in p.name):
                made[name]["provides"].add(info["soname"] or p.name)
                if "libc.so" == p.name:
                    made[name]["provides"].add("libc.so")
            made[name]["needs"].update(info["needed"])
            for bad in ("/build/", str(self.w)):
                if bad in info["runpath"]:
                    self.warn(f"{p.name}: RUNPATH points into the build tree: {info['runpath']}")
        out = []
        for name, t in trees.items():
            out.append(self.pack(name, t, made))
        with lock("repo"):
            old = Index()
            dests = []
            for name, tmp in out:
                dest = REPO / package_file(name, r.fullversion, self.conf["DISTRO_ARCH"])
                if name in old.pkgs and old.pkgs[name]["file"][0] != dest.name:
                    (REPO / old.pkgs[name]["file"][0]).unlink(missing_ok=True)
                os.rename(tmp, dest)
                dests.append(dest)
            # Subpackages that this recipe no longer produces.
            for n, i in old.pkgs.items():
                if i.get("base", [""])[0] == r.name and n not in trees:
                    (REPO / i["file"][0]).unlink(missing_ok=True)
            seeded = [n for n in seed_built() if n != r.name] + ([] if self.clean else [r.name])
            write_atomic(REPO / SEEDED, "".join(n + "\n" for n in seeded).encode())
            update_index(published={dest.name for dest in dests})
            collect_layers()
        return dests

    def tidy(self, name, t):
        """Enforce the file system layout and remove files we never ship."""
        if self.r.name != "andesite-base":
            for link, real in MERGED:
                d = t / link
                if d.is_symlink():
                    d.unlink()
                elif d.is_dir():
                    self.log(f"moving /{link} to /{real}")
                    merge_tree(d, t / real)
        for p in t.iterdir():
            if p.name not in TOPLEVEL:
                raise Error(f"{name}: installs to /{p.name}")
        for sub in ("usr/local", "build"):
            if (t / sub).exists() and self.r.name != "andesite-base":
                raise Error(f"{name}: installs to /{sub}")
        for dirpath, dirs, files in os.walk(t):
            for f in files:
                p = Path(dirpath) / f
                if f.endswith(".la") or f == ".packlist" or f == "perllocal.pod" or \
                        p.relative_to(t).as_posix() in ("usr/share/info/dir", "usr/lib/charset.alias"):
                    p.unlink()
        man = t / "usr/share/man"
        if man.is_dir():
            done = {}
            for p in sorted(man.rglob("*")):
                if p.is_dir() or p.suffix in (".gz", ".db"):
                    continue
                gz = p.with_name(p.name + ".gz")
                if p.is_symlink():
                    target = os.readlink(p)
                    p.unlink()
                    gz.unlink(missing_ok=True)
                    gz.symlink_to(target if target.endswith(".gz") else target + ".gz")
                    continue
                ino = p.stat().st_ino
                if ino in done:
                    os.link(done[ino], gz)
                else:
                    gz.write_bytes(gzip.compress(p.read_bytes(), 9, mtime=0))
                    gz.chmod(0o644)
                    done[ino] = gz
                p.unlink()
        # Empty directories left behind by the removals above.
        for d in ("usr/share/info", "usr/lib/pkgconfig"):
            with contextlib.suppress(OSError):
                (t / d).rmdir()

    def licenses(self, t):
        dest = t / "usr/share/licenses" / self.r.name
        if dest.exists() or self.srcdir == ".":
            return
        found = [p for p in sorted((self.w / "src" / self.srcdir).iterdir())
                 if re.match(r"(COPYING|LICEN[CS]E|COPYRIGHT|NOTICE)", p.name, re.I) and p.is_file() and not p.is_symlink()
                 and p.suffix not in (".py", ".c", ".h", ".sh") and p.stat().st_size < 300000]
        if found:
            dest.mkdir(parents=True)
            for p in found:
                shutil.copyfile(p, dest / p.name)
                (dest / p.name).chmod(0o644)

    def scan(self, name, t):
        out, seen = [], set()
        for dirpath, _, files in os.walk(t):
            for f in sorted(files):
                p = Path(dirpath) / f
                if p.is_symlink() or not p.is_file():
                    continue
                key = p.stat().st_ino
                if key in seen:
                    continue
                seen.add(key)
                if p.suffix == ".a":
                    if open(p, "rb").read(8) == b"!<arch>\n":
                        out.append((name, p, {"type": "ar", "needed": [], "soname": None, "runpath": ""}))
                    continue
                info = elf_info(p)
                if info:
                    out.append((name, p, info))
        return out

    def strip(self, paths):
        groups = {"--strip-all": [], "--strip-unneeded": [], "--strip-debug": []}
        for p in paths:
            info = elf_info(p)
            if info is None or info["type"] == "rel":
                mode = "--strip-debug"
            elif info["type"] == "other":
                continue
            elif info["type"] == "exec" or info.get("interp") and not info["soname"]:
                mode = "--strip-all"
            else:
                mode = "--strip-unneeded"
            groups[mode].append("/build/" + p.relative_to(self.w).as_posix())
        lines = []
        for mode, files in groups.items():
            for f in files:
                lines.append(f"strip -D -p {mode} {shlex.quote(f)} || echo \"warning: strip failed on \"{shlex.quote(f)}")
        if lines:
            (self.w / "meta/strip.sh").write_text("\n".join(lines) + "\n")
            self.log(f"stripping {len(lines)} files")
            self.run(["bash", "/build/meta/strip.sh"])

    def pack(self, name, t, made):
        r, main_pkg = self.r, name == self.r.name
        members, manifest, inodes, total = [], [], {}, 0
        for p in sorted(t.rglob("*"), key=lambda x: x.relative_to(t).as_posix()):
            rel = p.relative_to(t).as_posix()
            if re.search(r"[\n\t\r]", rel):
                raise Error(f"{name}: control character in path {rel!r}")
            st = p.lstat()
            ti = tarfile.TarInfo(rel)
            ti.mode = stat.S_IMODE(st.st_mode)
            ti.mtime = min(int(st.st_mtime), self.epoch)
            kind, sha, target = None, "-", ""
            if stat.S_ISDIR(st.st_mode):
                kind, ti.type = "d", tarfile.DIRTYPE
                ti.mtime = self.epoch
            elif stat.S_ISLNK(st.st_mode):
                target = os.readlink(p)
                if target.startswith(("/build/", str(self.w))):
                    raise Error(f"{name}: {rel} points into the build tree")
                kind, ti.type, ti.linkname, ti.mode, ti.mtime = "l", tarfile.SYMTYPE, target, 0o777, self.epoch
            elif stat.S_ISREG(st.st_mode):
                kind = "f"
                if st.st_ino in inodes:
                    first, sha = inodes[st.st_ino]
                    ti.type, ti.linkname = tarfile.LNKTYPE, first
                else:
                    sha = sha256_file(p)
                    inodes[st.st_ino] = (rel, sha)
                    ti.size = st.st_size
                    total += st.st_size
            else:
                raise Error(f"{name}: {rel} is a special file")
            size = st.st_size if kind == "f" else 0
            manifest.append(f"{kind}\t{ti.mode:04o}\t{size}\t{sha}\t{rel}" + (f"\t{target}" if target else "") + "\n")
            members.append((ti, p))
        paths = {ti.name for ti, _ in members}

        if main_pkg:
            v = {k: list(r.vars[k]) for k in ("depends", "provides", "conflicts", "replaces", "conffiles")}
            summary = r.summary
        else:
            v = {k: list(r.sub(k, name) or []) for k in ("provides", "conflicts", "replaces", "conffiles")}
            d = r.sub("depends", name)
            v["depends"] = list(d) if d is not None else [x for x in r.depends if DEP_RE.match(x)[1] != name]
            summary = r.sub("summary", name) or f"{r.summary} ({name[len(r.name) + 1:] if name.startswith(r.name + '-') else name})"
        needs = self.resolve_libs(name, v["depends"], made)
        for c in v["conffiles"]:
            if c.lstrip("/") not in paths:
                raise Error(f"{name}: conffile {c} is not in the package")
        if any(x.startswith("etc/") for x in paths):
            for ti, _ in members:
                if ti.name.startswith("etc/") and ti.isreg() and "/" + ti.name not in v["conffiles"]:
                    self.warn(f"{name}: /{ti.name} is not listed in conffiles")
        info = [("name", name), ("version", r.fullversion), ("arch", self.conf["DISTRO_ARCH"]), ("base", r.name),
                ("summary", summary), ("url", r.url), ("license", r.license), ("size", str(total)),
                ("builddate", str(self.epoch)), ("recipehash", self.recipe_hash)]
        for key, field in (("depend", "depends"), ("provide", "provides"), ("conflict", "conflicts"),
                           ("replace", "replaces"), ("conffile", "conffiles")):
            info += [(key, x) for x in v[field]]
        info += [("command", p[8:]) for p in sorted(paths) if re.fullmatch(r"usr/bin/[^/]+", p)]
        info += [("app", a) for a in desktop_apps(t)]
        info += [("soname", x) for x in sorted(made[name]["provides"])]
        info += [("needs", x) for x in sorted(needs)]
        meta = [(".PKGINFO", "".join(f"{k} = {x}\n" for k, x in info)), (".FILES", "".join(manifest))]
        inst = r.dir / ("install.sh" if main_pkg else f"install-{name}.sh")
        if inst.exists():
            meta.append((".INSTALL", inst.read_text()))
        out = REPO / f".{name}.{os.getpid()}.tmp"
        level = "-19" if total < 100 << 20 else "-14"
        with open(out, "wb") as f:
            z = subprocess.Popen(["zstd", "-q", level, "-T2", "-c"], stdin=subprocess.PIPE, stdout=f)
            with tarfile.open(fileobj=z.stdin, mode="w|", format=tarfile.GNU_FORMAT, bufsize=1 << 16) as tar:
                for n, text in meta:
                    ti = tarfile.TarInfo(n)
                    data = text.encode()
                    ti.size, ti.mode, ti.mtime = len(data), 0o644, self.epoch
                    tar.addfile(ti, io.BytesIO(data))
                for ti, p in members:
                    if ti.isreg():
                        with open(p, "rb") as g:
                            tar.addfile(ti, g)
                    else:
                        tar.addfile(ti)
            z.stdin.close()
            if z.wait():
                out.unlink()
                raise Error("zstd failed")
        self.log(f"{name}: {len(members)} files, {total / 1048576:.1f} MiB installed; depends {' '.join(v['depends']) or '-'}")
        return name, out

    def resolve_libs(self, name, depends, made):
        """Find the package of every needed library; add dependencies that were forgotten."""
        idx = self.index
        own_all = {n: m["provides"] for n, m in made.items()}
        needs = made[name]["needs"] - own_all[name]
        if not needs:
            return needs
        # finish() replaces the old outputs of this recipe and removes retired
        # subpackages. Neither their old SONAMEs nor dependencies describe the
        # new packages; sibling providers come from made instead.
        retiring = set(made) | {n for n, i in idx.pkgs.items()
                                if i.get("base", [""])[0] == self.r.name}
        have, _ = idx.closure([d for d in depends if DEP_RE.match(d)], skip=retiring)
        declared = {DEP_RE.match(d)[1] for d in depends}
        for so in sorted(needs):
            sib = next((n for n in made if so in own_all[n]), None)
            if sib:
                if sib not in declared:
                    self.log(f"{name}: adding dependency {sib} (for {so})")
                    depends.append(sib)
                    declared.add(sib)
                continue
            if any(so in idx.pkgs[n].get("soname", []) for n in have):
                continue
            prov = [n for n, i in idx.pkgs.items() if n not in retiring and so in i.get("soname", [])]
            if prov:
                pick = next((n for n in prov if n in self.closure), sorted(prov)[0])
                self.warn(f"{name} needs {so} from {pick}, which is not a declared dependency; added")
                depends.append(pick)
                declared.add(pick)
                more, _ = idx.closure([pick], skip=retiring)
                have += more
            else:
                self.warn(f"{name} needs {so}, which no package provides")
        return needs


_DRIVER = r'''
export SRC PKG RECIPE
. /build/meta/distro.conf
RECIPE=/build/recipe
. /build/recipe/recipe.sh
install_script() {{
    ( . "/build/meta/install.$1"; if command -v post_install >/dev/null; then post_install "$2"; fi ) \
        || echo "warning: install script of $1 failed in the build root"
}}
{runs}
for t in /usr/lib/quarry/triggers/*; do
    [ -f "$t" ] || continue
    $(sed -n 's/^run = //p' "$t") >/dev/null 2>&1 || echo "warning: trigger ${{t##*/}} failed in the build root"
done
phase() {{
    echo "==> $1"
    ( set -e; cd /build/src/{srcdir}; "$1" )
    local rc=$?
    if [ $rc != 0 ]; then echo "==> $1 failed with status $rc"; exit $rc; fi
}}
{prepare}
{build}
{check}
phase package
export SUBPKG
{subs}
exit 0
'''


def merge_tree(src, dst):
    dst.mkdir(parents=True, exist_ok=True)
    for p in list(src.iterdir()):
        q = dst / p.name
        if p.is_dir() and not p.is_symlink() and q.is_dir():
            merge_tree(p, q)
            continue
        if p.is_symlink():
            # /usr/sbin/x -> ../bin/x would point at itself after the move.
            tgt = os.path.normpath(os.path.join(os.path.dirname(q), os.readlink(p)))
            if os.path.exists(q) and (tgt == str(q) or os.path.basename(tgt) == p.name):
                p.unlink()
                continue
        os.rename(p, q)
    src.rmdir()


def is_built(recipe, index):
    # A cache restore can leave the index intact but omit or truncate a package.
    # Check every output before hashing the source tree once for the whole recipe.
    names = [recipe.name] + recipe.subpackages
    for name in names:
        info = index.pkgs.get(name)
        if not info or info.get("version") != [recipe.fullversion]:
            return False
        try:
            archive = index.directory / info["file"][0]
            st = archive.stat()
            if not stat.S_ISREG(st.st_mode) or info.get("csize") != [str(st.st_size)]:
                return False
            # Size alone cannot detect an interrupted or tampered cache restore.
            # The index already records the package digest, so verify it before
            # allowing buildall to skip the recipe.
            if info.get("sha256") != [sha256_file(archive)]:
                return False
        except (KeyError, FileNotFoundError):
            # A parallel publisher may remove this archive after stat().
            return False
    digest = recipe.hash
    return all(index.pkgs[n].get("recipehash") == [digest] for n in names)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--enter":
        main(lambda: enter_main(sys.argv[2]))
