# quarry, the package manager

`quarry(8)` documents every command and option. This page is the short tour,
followed by how it works inside.

## Everyday use

```sh
quarry search editor            # look for something
quarry info vim                 # what is it, what does it need
doas quarry install vim         # install it and its dependencies
doas quarry remove vim          # and remove it again
doas quarry autoremove          # drop dependencies nothing needs any more
doas quarry upgrade             # refresh the index, upgrade everything
quarry owner /usr/bin/awk       # which package is this file from
quarry verify                   # has anything been changed or damaged
```

`-y` answers the question in advance. `quarry list -e` shows what was installed
on request, which together with `/etc` describes a system.

Requesting an already installed dependency with `quarry install` marks it as
explicit, so `autoremove` will keep it. Download-only, declined and rejected
requests leave the reason unchanged. Use `quarry mark dependency <name>` to
let `autoremove` manage it again.

After an upgrade, look for `*.new` files in `/etc`: they are new defaults for
configuration you have changed. Merge what you want and delete them.

## Repositories

One file per repository in `/etc/quarry.d/`, read in alphabetical order; the
first repository that has a package wins, so `00-local.repo` overrides the
official `andesite.repo`.

```ini
url = file:///srv/packages
signature = required
enabled = yes
```

To run your own: build packages with `tools/mkpkg`, which keeps a signed index
in `build/repo`, publish that directory on any web server, and put your
`keys/andesite.pub` in `/usr/share/quarry/keys/` under another name.

## Trust

The index `andesite.db` is signed with Ed25519 (`andesite.db.sig`) and carries
the SHA-256 checksum and size of every package. A package that does not match is
not opened. Each file is checked again, while it is unpacked, against the
manifest in its package. The index has a serial number, and quarry refuses to go
back to an older one, so a mirror cannot undo an update quarry has already seen.
Local files (`quarry install ./x.qpk`) and `--allow-unsigned` skip the signature,
never the rest.

An archive is treated as hostile input: paths with `..`, files installed through
links of the same package, links outside the package, device nodes and anything
that is not in the manifest are refused. All file access goes through
`openat2(RESOLVE_IN_ROOT)`, so with `--root` even absolute symlinks inside the
target cannot lead out of it.

## Resolving

There is one version of each package per repository, so quarry does not search.
It starts with the installed set, adds what was asked for, and repairs until
nothing changes: missing dependencies are added, `replaces` is honoured, and an
installed package that would lose a dependency is upgraded, or the operation is
refused. Packages also record the sonames they provide and need. An upgrade that
would take `libssl.so.3` away from an installed program pulls in the rebuilt
program too, or is refused.

Version numbers compare piecewise: numbers as numbers, letters as text, a number
is newer than a letter, `~` sorts before everything, and `alpha`, `beta`, `pre`,
`rc` and `dev` mark versions before the release (`1.0rc1 < 1.0 < 1.0a`).

## Surviving a crash

Everything is downloaded and checked, and file conflicts are detected, before
the first change. Then, package by package:

1. The new record is written to `/var/lib/quarry/journal/`.
2. All files are unpacked under temporary names (`.quarry~N`) beside their
   destinations. The running system does not notice.
3. The disk is synced and `journal/plan` is written. This is the point of no return.
4. Files are renamed into place, files of the old version removed, and the
   record moves to `/var/lib/quarry/installed/<name>/`.

If the machine stops before step 3, the next run deletes the temporary files; if
after, it repeats step 4. Install scripts run at the end of the operation from a
list in `/var/lib/quarry/pending`, which survives too. `tests/quarry` kills
quarry at every one of these points and checks the result.

Ctrl-C stops after the current package, never within one.

quarry itself is linked statically: it works while the C library is replaced, or
broken.

## Source

`src/quarry`, C11, plus Monocypher for Ed25519 in `vendor/`. Run its tests with
`tests/quarry/run.sh`; they also run under AddressSanitizer and
UndefinedBehaviorSanitizer.
