"""Names to try in Debian's index for a downloaded program's library requirements.

These are hints. A candidate still has to supply the requested library for
the right architecture. This module does not open files or consult the index.
"""
import re

_LIBRARY = re.compile(r"(lib[A-Za-z0-9+.-]+)\.so\.([0-9]+(?:\.[0-9]+)*)"
                      r"(?:\(([A-Za-z0-9._+-]*)\)(?:\(64bit\))?)?")
_GLIBC = re.compile(r"GLIBC_([0-9]+(?:\.[0-9]+)+)")


def _library(requirement):
    return _LIBRARY.fullmatch(requirement) if len(requirement) <= 255 else None


def candidates(requirement):
    """Possible Debian binary package names for an ELF soname or RPM dependency."""
    m = _library(requirement)
    if not m:
        return ()
    stem = m[1].lower()
    # Separate adjacent numbers, as in libgtk-3-0 and libx11-6.
    name = stem + ("-" if stem[-1].isdigit() else "") + m[2]
    return name, name + "t64"


def minimum_glibc(requirements):
    """Highest numeric GLIBC symbol version requested, or None if none is given."""
    highest = ()
    for requirement in requirements:
        m = _library(requirement)
        version = _GLIBC.fullmatch(m[3] or "") if m else None
        if version:
            highest = max(highest, tuple(map(int, version[1].split("."))))
    return ".".join(map(str, highest)) if highest else None
