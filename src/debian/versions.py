"""Debian's version numbers and dependencies (Debian policy, 5.6.12 and 7.1)."""
import re

NAME = r"[a-z0-9][a-z0-9+.-]*"
I386 = "i386-"  # the 32-bit package of a name; only those that exist for no other kind of computer are listed so
ONLY64 = ":amd64"  # behind a name in a dependency: this one even for a 32-bit program
_DEPENDENCY = re.compile(rf"({NAME})(?::(any|native|amd64|[a-z0-9-]+))?(?:\s*\((<<|<=|=|>=|>>)\s*([^\s)]+)\s*\))?(?:\s*\[[^]]*\])?")


def _order(c):
    if c == "~":
        return -1
    if not c or c.isdigit():
        return 0
    return ord(c) + (0 if c.isalpha() else 256)


def _part(x, y):
    while x or y:
        while (x and not x[0].isdigit()) or (y and not y[0].isdigit()):
            diff = _order(x[:1]) - _order(y[:1])
            if diff:
                return diff
            # a side that has come to a number or its end waits there
            x, y = (x if x[:1].isdigit() else x[1:]), (y if y[:1].isdigit() else y[1:])
        i, j = re.match(r"[0-9]*", x)[0], re.match(r"[0-9]*", y)[0]
        diff = int(i or 0) - int(j or 0)
        if diff:
            return diff
        x, y = x[len(i):], y[len(j):]
    return 0


def split(version):
    epoch, colon, rest = version.partition(":")
    if not colon:
        epoch, rest = "0", version
    upstream, dash, revision = rest.rpartition("-")
    return int(epoch), upstream if dash else rest, revision if dash else "0"


def compare(a, b):
    (e, u, r), (f, v, s) = split(a), split(b)
    return e - f or _part(u, v) or _part(r, s)


def accepts(version, op, wanted):
    if not op:
        return True
    sign = compare(version, wanted)
    return {"=": sign == 0, ">>": sign > 0, "<<": sign < 0, ">=": sign >= 0, "<=": sign <= 0}[op]


def dependencies(field):
    """[[(name, operator, version), ...], ...]: each inner list is a choice. What is meant for one
    kind of computer only is called i386-NAME, as in the catalogue, or NAME:amd64."""
    groups = []
    for group in filter(None, (g.strip() for g in (field or "").split(","))):
        choice = []
        for one in group.split("|"):
            m = _DEPENDENCY.fullmatch(one.strip())
            if not m:
                raise ValueError(f"cannot read the dependency '{one.strip()}'")
            if m[2] in (None, "any", "native", "amd64", "i386"):
                choice.append(({"i386": I386}.get(m[2], "") + m[1] + (ONLY64 if m[2] == "amd64" else ""), m[3], m[4]))
        groups.append(choice)
    return groups


# The local binary-package subset: a comma-separated list of names, optionally
# providing an exact Debian version. No alternatives or architecture syntax.
_PROVIDE = re.compile(rf"({NAME})(?:\s*\(\s*=\s*([0-9][0-9A-Za-z.+:~-]*)\s*\))?")


def _provided_version(version):
    try:
        _, upstream, revision = split(version)
    except ValueError:
        return False
    return (re.fullmatch(r"[0-9][0-9A-Za-z.+:~-]*", upstream) is not None
            and re.fullmatch(r"[0-9A-Za-z.+~]+", revision) is not None)


def provides(field):
    """Return [(virtual name, provided version or None)] for a local .deb."""
    result = []
    if not field or not field.strip():
        return result
    for one in field.split(","):
        m = _PROVIDE.fullmatch(one.strip())
        if not m or (m[2] is not None and not _provided_version(m[2])):
            raise ValueError(f"cannot read Provides entry '{one.strip()}'")
        result.append(m.groups())
    return result


def for_quarry(version):
    """The same version in Quarry's characters. Quarry has no epoch; `newer` in helper.py looks after that."""
    _, upstream, revision = split(version)
    clean = lambda s: re.sub(r"[^A-Za-z0-9.+~]", ".", s)
    return f"{clean(upstream)}-{clean(revision)}"
