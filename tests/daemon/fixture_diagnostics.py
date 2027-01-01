"""Failure-only diagnostics for the private daemon test fixtures.

Never print records, password hashes, log text, request arguments or paths.
"""
from contextlib import contextmanager
import os
from pathlib import Path
import re
import shlex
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


def _fixture_bytes(path, limit=1 << 20):
    # This is a tiny generated fixture, not the host account database.
    # Do not read through a symlink, block on a FIFO, or read an unbounded file.
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
        with os.fdopen(fd, "rb") as f:
            if not stat.S_ISREG(os.fstat(f.fileno()).st_mode):
                return None
            data = f.read(limit)
            return None if len(data) == limit else data
    except OSError:
        return None


def _passwd_row(path, name):
    data = _fixture_bytes(path)
    if data is None:
        return "unavailable"
    key = name.encode()
    return "yes" if any(line.partition(b":")[:2] == (key, b":") for line in data.splitlines()) else "no"


def _shadow_field(path, name):
    data = _fixture_bytes(path)
    if data is None:
        return "unavailable"
    key = name.encode()
    rows = [line for line in data.splitlines() if line.partition(b":")[:2] == (key, b":")]
    if not rows:
        return "no-row"
    fields = rows[0].split(b":") if len(rows) == 1 else []
    if len(fields) != 9:
        return "unavailable"
    field = fields[1]
    if not field:
        return "empty"
    if field.startswith((b"!", b"*")):
        return "locked"
    # The daemon writes this format. This is not proof of a correct password.
    if re.fullmatch(rb"\$6\$rounds=50000\$[./A-Za-z0-9]{16}\$[./A-Za-z0-9]{86}", field):
        return "expected-format"
    return "other"


def _marker(path):
    try:
        return "yes" if stat.S_ISDIR(path.lstat().st_mode) else "unavailable"
    except FileNotFoundError:
        return "no"
    except OSError:
        return "unavailable"


def wrap_creation_helper(helper, root, markers):
    """Instrument only the generated FirstStart fixture's existing helper link.

    The wrapper adds a child process and may perturb timing. A returned marker
    means the real command returned, not that andesited drained its pipes.
    Empty marker directories require no content read or write through a link.
    """
    if (not helper.is_symlink() or not root.is_absolute() or not markers.is_absolute() or
            root.parent != helper.parent.parent or markers.parent != root.parent or
            _kind(root, stat.S_ISDIR) != "yes" or _kind(helper.parent, stat.S_ISDIR) != "yes"):
        raise ValueError("invalid creation fixture")
    real = helper.resolve(strict=True)
    markers.mkdir(mode=0o700)
    q = shlex.quote
    script = f"""#!/bin/sh
# Accept exactly the scratch-prefix invocation used by the daemon's test mode.
[ "$#" -eq 9 ] && [ "$1" = -P ] && [ "$2" = {q(str(root))} ] &&
    [ "$3" = -m ] && [ "$4" = -c ] && [ "$6" = -G ] && [ "$8" = -- ] || exit 125
mkdir -m 700 {q(str(markers / "started"))} 2>/dev/null || :
{q(str(real))} "$@"
status=$?
if [ "$status" -eq 0 ]; then
    mkdir -m 700 {q(str(markers / "returned-ok"))} 2>/dev/null || :
else
    mkdir -m 700 {q(str(markers / "returned-failed"))} 2>/dev/null || :
fi
exit "$status"
"""
    helper.unlink()
    helper.write_text(script)
    helper.chmod(0o700)


def _stage_progress(root, name, markers):
    root, markers = Path(root), Path(markers)
    started = returned = field = "unavailable"
    if _kind(markers, stat.S_ISDIR) == "yes":
        started = _marker(markers / "started")
        ok, failed = (_marker(markers / "returned-ok"), _marker(markers / "returned-failed"))
        if (ok, failed) == ("yes", "no"):
            returned = "ok"
        elif (ok, failed) == ("no", "yes"):
            returned = "failed"
        elif (ok, failed) == ("no", "no"):
            returned = "no"
    if (name not in ("", ".", "..") and Path(name).name == name and
            _kind(root, stat.S_ISDIR) == "yes" and _kind(root / "etc", stat.S_ISDIR) == "yes"):
        field = _shadow_field(root / "etc/shadow", name)
    return f"helper-started={started}, helper-returned={returned}, shadow-field={field}"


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
def creation_diagnostics(root, name, markers=None):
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
        if markers is not None:
            try:
                progress += ", " + _stage_progress(root, name, markers)
            except Exception:
                progress += ", stage progress unavailable"
        error.add_note(f"CreateUser fixture after {elapsed:.3f}s: {progress}")
        raise
