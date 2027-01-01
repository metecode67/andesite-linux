"""Names to try in Debian's index for a downloaded program's library requirements.

These are hints. A candidate still has to supply the requested library for
the right architecture. This module does not open files or consult the index.
"""
import re

_LIBRARY = re.compile(r"(lib[A-Za-z0-9+._-]+|ld-linux(?:-x86-64)?)\.so\.([0-9]+(?:\.[0-9]+)*)"
                      r"(?:\(([A-Za-z0-9._+-]*)\)(?:\(64bit\))?)?")
_GLIBC = re.compile(r"GLIBC_([0-9]+(?:\.[0-9]+)+)")

# Providers from Debian 13's amd64 library package file lists. Keep these
# exact ABI names: a future ABI need not be in the same binary package.
_GLIBC_LIBS = {
    ("libc", "6"), ("libm", "6"), ("libmvec", "1"), ("libdl", "2"),
    ("libpthread", "0"), ("librt", "1"), ("libresolv", "2"),
    ("libanl", "1"), ("libutil", "1"),
    ("ld-linux-x86-64", "2"), ("ld-linux", "2"),
}
_PROVIDERS = {
    ("libz", "1"): ("zlib1g",),
    ("libcrypto", "3"): ("libssl3", "libssl3t64"),
    ("libxml2", "2"): ("libxml2",),
    ("libjpeg", "62"): ("libjpeg62-turbo",),
}


def _library(requirement):
    return _LIBRARY.fullmatch(requirement) if len(requirement) <= 255 else None


def candidates(requirement):
    """Possible Debian binary package names for an ELF soname or RPM dependency."""
    m = _library(requirement)
    if not m:
        return ()
    stem, abi = m[1].lower(), m[2]
    if (stem, abi) in _GLIBC_LIBS:
        return ("libc6",)
    if not stem.startswith("lib"):
        return ()
    known = _PROVIDERS.get((stem, abi), ())
    stem = stem.replace("_", "-")  # libgcc_s -> libgcc-s; Debian names do not use underscores
    # Separate adjacent numbers, as in libgtk-3-0 and libx11-6.
    name = stem + ("-" if stem[-1].isdigit() else "") + m[2]
    return tuple(dict.fromkeys((*known, name, name + "t64")))


def minimum_glibc(requirements):
    """Highest numeric GLIBC symbol version requested, or None if none is given."""
    highest = ()
    for requirement in requirements:
        m = _library(requirement)
        version = _GLIBC.fullmatch(m[3] or "") if m else None
        if version:
            highest = max(highest, tuple(map(int, version[1].split("."))))
    return ".".join(map(str, highest)) if highest else None
