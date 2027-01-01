"""Failure-only diagnostics for the private daemon test fixtures.

Never print records, password hashes, log text, request arguments or paths.
"""
from contextlib import contextmanager
import os
from pathlib import Path
import stat
import time


def _kind(path, predicate):
    """Check an entry without following symlinks."""
    try:
        mode = path.lstat().st_mode
    except FileNotFoundError:
        return "no"
    except OSError:
        return "unavailable"
    if stat.S_ISLNK(mode):
        return "unavailable"
    return "yes" if predicate(mode) else "no"


def _passwd_row(path, name):
    # This is a tiny generated fixture, not the host account database.
    # Do not read through a symlink, block on a FIFO, or read an unbounded file.
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
        with os.fdopen(fd, "rb") as f:
            if not stat.S_ISREG(os.fstat(f.fileno()).st_mode):
                return "unavailable"
            data = f.read(1 << 20)
            if len(data) == 1 << 20:
                return "unavailable"
    except OSError:
        return "unavailable"
    key = name.encode()
    return "yes" if any(line.partition(b":")[:2] == (key, b":") for line in data.splitlines()) else "no"


def _creation_progress(root, name):
    root = Path(root)
    # The caller supplies a private fixture root and one generated account name.
    if name in ("", ".", "..") or Path(name).name != name or _kind(root, stat.S_ISDIR) != "yes":
        return "passwd-row=unavailable, home-dir=unavailable, shadow-lock=unavailable"
    etc, home = root / "etc", root / "home"
    if _kind(etc, stat.S_ISDIR) == "yes":
        row = _passwd_row(etc / "passwd", name)
        lock = _kind(etc / "shadow.lock", lambda _: True)
    else:
        row = lock = "unavailable"
    home_status = _kind(home, stat.S_ISDIR)
    present = _kind(home / name, stat.S_ISDIR) if home_status == "yes" else home_status
    return f"passwd-row={row}, home-dir={present}, shadow-lock={lock}"


@contextmanager
def creation_diagnostics(root, name):
    """Attach bounded fixture progress to the original failure; do not retry."""
    start = time.monotonic()
    try:
        yield
    except Exception as error:
        elapsed = time.monotonic() - start
        try:
            progress = _creation_progress(root, name)
        except Exception:
            # Diagnostics must not mask the original test failure.
            progress = "fixture progress unavailable"
        error.add_note(f"CreateUser fixture after {elapsed:.3f}s: {progress}")
        raise
