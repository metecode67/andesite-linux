"""Names to try in Debian's index for the libraries that a downloaded program requires, written as in its
ELF file ("libz.so.1") or as an .rpm does ("libz.so.1(ZLIB_1.2)(64bit)").

These are hints. Whether a candidate has the library, and for the right processor, its files have to say.
This module opens no file and does not ask the index."""
import re

_NEED = re.compile(r"((lib[A-Za-z0-9+._-]+?|ld-linux(?:-x86-64)?)\.so(?:\.([0-9]+(?:\.[0-9]+)*))?)(?:\(([A-Za-z0-9._+-]*)\)(?:\(64bit\))?)?")
_GLIBC = re.compile(r"GLIBC_([0-9]+(?:\.[0-9]+)+)")
# Where Debian's package is not named after the library
_NAMES = {lib: package for libs, package in (
    ("libc.so.6 libm.so.6 libmvec.so.1 libdl.so.2 libpthread.so.0 librt.so.1 libresolv.so.2 libutil.so.1 libanl.so.1 ld-linux-x86-64.so.2 ld-linux.so.2", "libc6"),
    ("libglib-2.0.so.0 libgio-2.0.so.0 libgobject-2.0.so.0 libgmodule-2.0.so.0 libgthread-2.0.so.0", "libglib2.0-0"),
    ("libgdk-3.so.0", "libgtk-3-0"),
    ("libgdk-x11-2.0.so.0 libgtk-x11-2.0.so.0", "libgtk2.0-0"),
    ("libgcc_s.so.1", "libgcc-s1"),
    ("libz.so.1", "zlib1g"),
    ("libcrypto.so.3", "libssl3"),
    ("libbz2.so.1 libbz2.so.1.0", "libbz2-1.0"),
    ("libjpeg.so.62", "libjpeg62-turbo"),
    ("libnss3.so libnssutil3.so libsmime3.so libssl3.so", "libnss3"),
    ("libnspr4.so libplc4.so libplds4.so", "libnspr4"),
) for lib in libs.split()}


def _need(requirement):
    return _NEED.fullmatch(requirement) if len(requirement) <= 255 else None


def candidates(requirement):
    """Debian packages that may have the library, the likeliest first. "t64" is in the names of those that
    were built anew for dates after 2038."""
    m = _need(requirement)
    if not m:
        return ()
    name = _NAMES.get(m[1])
    if not name and (icu := re.fullmatch(r"libicu[a-z0-9]+\.so\.(\d+)", m[1])):
        name = "libicu" + icu[1]
    if not name:
        if not m[3] or m[2].startswith("ld-"):
            return ()
        stem = m[2].lower().replace("_", "-")
        name = stem + "-" * stem[-1].isdigit() + m[3]  # libgtk-3-0, but libcups2
    return name, name + "t64"


def minimum_glibc(requirements):
    """The newest version of glibc that is asked for, or None. It is a lower bound: a program may need more
    than its symbols say."""
    highest = ()
    for requirement in requirements:
        m = _need(requirement)
        if not m or _NAMES.get(m[1]) != "libc6":
            continue
        if version := _GLIBC.fullmatch(m[4] or ""):
            highest = max(highest, tuple(map(int, version[1].split("."))))
        elif m[4] == "GLIBC_ABI_DT_RELR":  # a way to store addresses, which 2.36 was the first to read
            highest = max(highest, (2, 36))
    return ".".join(map(str, highest)) or None
