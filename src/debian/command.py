#!/usr/bin/python3 -I
"""quarry-debian: looks through the programs that Debian offers. quarry installs them."""
import argparse
import os
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))

from archive import I386, Catalogue  # noqa: E402
from resolve import NATIVE, Unavailable, resolve  # noqa: E402
from worker import With, local, upgrade_status  # noqa: E402

CATALOGUE, INSTALLED = Path("/var/cache/quarry-debian/catalogue.db"), Path("/var/lib/quarry/installed")


def installed(name):
    try:
        return re.search(r"^debversion = (.*)$", (INSTALLED / f"debian-{name}/info").read_text(), re.M)[1]
    except (OSError, TypeError):
        return ""


def human(n):
    return f"{n / (1 << 20):.1f} MiB" if n < 1 << 30 else f"{n / (1 << 30):.2f} GiB"


def main():
    ap = argparse.ArgumentParser(prog="quarry-debian", description="Looks through the programs that Debian offers.",
                                 epilog="Install one with: doas quarry install debian-NAME, or: doas quarry install ./FILE.deb")
    ap.add_argument("--porcelain", action="store_true", help="tab-separated lines for programs")
    sub = ap.add_subparsers(dest="action", required=True)
    s = sub.add_parser("search", help="find packages by name or summary")
    s.add_argument("words", nargs="+")
    s = sub.add_parser("info", help="describe a package and what it needs")
    s.add_argument("name", help="a package, or the path of a .deb file")
    sub.add_parser("apps", help="the programs that have a window")
    o = ap.parse_args()
    if not CATALOGUE.exists():
        sys.exit("There is no list of packages yet. Get it with: doas quarry sync")
    cat = Catalogue(CATALOGUE)
    title = cat.meta("title")
    if o.action == "search":
        hidden = tuple(NATIVE) + tuple(I386 + name for name in NATIVE)
        for r in cat.search(o.words, exclude=hidden):
            have = installed(r["name"])
            if o.porcelain:
                print(f"package\tdebian-{r['name']}\t{r['version']}\t{have}\t{r['section']}\t{r['summary']}")
            else:
                print(f"debian-{r['name']} {r['version']}{' [installed]' if have else ''}\n    {r['summary']}")
        return
    if o.action == "apps":
        if o.porcelain:
            print(f"source\t{title}")
        # a package can come from several suites; the name for people is the same
        rows = cat.db.execute("SELECT package, id, name, summary, categories, icon FROM apps GROUP BY package, id ORDER BY name COLLATE NOCASE")
        for r in rows:
            if r["package"] in NATIVE or cat.get(r["package"]) is None:
                continue
            if o.porcelain:
                print("\t".join(("app", f"debian-{r['package']}", *(str(r[k]) for k in ("id", "name", "summary", "categories", "icon")))))
            else:
                print(f"{r['name']} (debian-{r['package']})\n    {r['summary']}")
        return
    if "/" in o.name or o.name.endswith(".deb"):
        r = local(os.path.abspath(o.name))
        name, files, origin = r["name"], {r["name"]: r}, "a file"
    else:
        name = o.name.removeprefix("debian-")
        r, files = cat.get(name), {}
        if r is None:
            sys.exit(f"{title} has no package {name}")
        origin = f"{title}, {r['origin']}"
    small = name.startswith(I386) and not cat.has_i386()  # the list comes with the first one that is installed
    try:
        plain = name.removeprefix(I386)
        if plain in NATIVE:
            raise Unavailable(f"Andesite has its own {plain}")
        try:
            chosen = {name: r} if small else resolve(With(cat, files), [name], title)[0]
        except Unavailable as e:
            if not e.wide or cat.has_i386():
                raise
            chosen = {name: r}  # it names a 32-bit one
        new = []
        for c in chosen.values():
            if c["name"] in files:
                new.append(c)
                continue
            have = installed(c["name"])
            if not have or upgrade_status(c["version"], have)[0]:
                new.append(c)
        problem = ""
    except Unavailable as e:
        new, problem = [], str(e)
    facts = [("name", "debian-" + name), ("version", r["version"]), ("installed", installed(name)), ("summary", r["summary"]), ("url", r["homepage"]),
             ("source", origin), ("download", sum(c["size"] for c in new if c["name"] not in files)), ("disk", sum(int(c["installed"] or 0) for c in new)),
             ("packages", len(new)), ("problem", problem)]
    for k, v in facts:
        if o.porcelain:
            print(f"{k}\t{v}")
        elif v not in ("", 0) or k == "packages":
            print(f"{k.capitalize() + ':':12}{human(v) if k in ('download', 'disk') else v}")


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        os._exit(1)
    except (OSError, ValueError) as e:
        sys.exit(f"quarry-debian: {e}")
