# quarry, the package manager

`quarry(8)` is the manual page. This page is the short tour, followed by how it
works inside. `quarry --help` also lists the repository-maintainer commands
(`keygen`, `sign`, `check-signature` and `vercmp`) that are not in the manual.

## Everyday use

```sh
quarry search editor            # look for something
quarry info vim                 # what is it, what does it need
quarry --dry-run install vim    # preview dependencies and disk usage
doas quarry install vim         # install it and its dependencies
doas quarry remove vim          # and remove it again
doas quarry autoremove          # drop dependencies nothing needs any more
doas quarry upgrade             # refresh the index, upgrade everything
quarry owner /usr/bin/awk       # which package is this file from
quarry verify                   # compare installed files with their manifests
```

`-y` answers the question in advance. `quarry list -e` shows what was installed
on request, `quarry list -u` shows upgrades known from the saved repository
indexes, and `quarry list -r` lists the packages in the repositories, marking
installed ones. The explicit list together with `/etc` describes a system.
`quarry verify` reports changed configuration files but does not fail for them.

`doas quarry sync` refreshes the saved repository indexes without installing
updates. Then `quarry list -u` shows the upgrades found. The list can be empty
if no index has been saved yet; an empty list does not by itself mean the system
is up to date.

Requesting an already installed dependency with `quarry install` marks it as
explicit, so `autoremove` will keep it. Download-only, declined and rejected
requests leave the reason unchanged. Use `quarry mark dependency <name>` to
let `autoremove` manage it again.

Use `--dry-run` with `install`, `upgrade`, `remove` or `autoremove` to see
the plan without root access. It leaves the cache and installed files untouched.
By default, `quarry --dry-run upgrade` tries to fetch and verify fresh indexes
in memory without saving them, but may use saved indexes when a mirror is
unavailable or stale. To preview using only the saved indexes, run
`quarry --dry-run --no-refresh upgrade`.

`doas quarry --no-refresh upgrade` uses the saved indexes for the actual
upgrade. It may still download package archives. If no repository index is
saved, it fails: run `doas quarry sync` first. `--no-refresh` cannot be combined
with `--repo` for an upgrade.

Checks that require package contents (file conflicts) and the free-space
check happen only in an actual transaction.
For scripts, `--dry-run --porcelain` prints one tab-separated line per change:
the action (`install`, `upgrade`, `downgrade`, `reinstall`, `remove` or
`explicit`), package name, old version and new version. A dash means there is
no version on that side. `--porcelain` with `list` or `info` prints
`key = value` records, and in a transaction it prints `progress` lines;
`quarry(8)` describes those formats.

Configuration files you have changed are never overwritten. After an upgrade,
when you changed the file and the package's version of it also changed, the new
default is placed beside it as `file.new` (for example `/etc/foo.conf.new`); merge
what you want and delete it. The same happens when installing over an existing
configuration file that differs from the package's default: the default is kept
as `file.new`. A configuration file you deleted does not come back, though a new
default may still appear as `file.new` if the package changed it. When a package
is removed, or no longer marks a changed file as configuration, the changed file
is kept as `file.saved`.

With `mandoc` installed, package changes to files under `/usr/share/man/`
normally rebuild a quick manual index for name and description searches such
as `man -k` and ordinary `apropos` queries. Advanced `apropos` macro-key
searches (for example, command options with `Fl=`) may need a full index. To
rebuild the full index for that manual tree as an administrator, run
`doas makewhatis -T utf8 /usr/share/man`. The next package transaction that
changes files under `/usr/share/man/` and runs the trigger rebuilds the quick
index again.

## Repositories

Each `*.repo` file in `/etc/quarry.d/` describes one repository; files are read
in alphabetical order, and the first repository that has a package wins. To add
a signed repository whose packages may override the official ones, create
`/etc/quarry.d/00-local.repo` as root with these contents (substitute the
repository's real address):

```ini
url = file:///srv/packages
signature = required
enabled = yes
```

The address must be a `file:///`, `http://` or `https://` URL (a leading `/` is
taken as `file:///`) and point to a directory containing the packages,
`andesite.db` and `andesite.db.sig`. `enabled` defaults to `yes` and `signature`
to `required`. Install the repository's **public** signing key, obtained from a
trusted source, under a distinct filename ending in `.pub` in
`/usr/share/quarry/keys/`. For example:

```sh
doas install -m 644 /path/to/local.pub /usr/share/quarry/keys/local.pub
doas quarry sync
quarry list -r
```

**Trust a repository key only if you trust its maintainer to supply system
software.** All keys in that directory are trusted for all signed
repositories; they are not tied to the repository's name or address. Packages
may run install scripts as root. A local repository with higher priority can
replace official packages with its own versions.

If you are maintaining your own repository, see [Making packages](packaging.md#signing)
for key setup. Build the host tool with `make host` and set up your own key
before building packages. Rebuild a signed index with
`sudo tools/mkrepo --require-signature` before publishing the package
files and the index/signature pair. Never publish the secret key.

For a one-off install without adding a repository file or installing its key
system-wide, explicitly supply the repository directory or URL and public key:

```sh
doas quarry --repo /srv/packages --key /path/to/local.pub install PACKAGE
```

Replace `PACKAGE` with the package name. This is a real install, not a dry run.
With `--repo`, Quarry uses only that repository and will not look in the official
repositories to find missing dependencies. With `--key`, it trusts only the
supplied key (which may be repeated) for this command; `--repo` also works with
the queries `info`, `search`, `provides` and `list`.

To install into an empty root with repository definitions from the host,
use `--repo-dir` with `install`. For example, preview a new base system in an
existing empty directory with the following command.

```sh
quarry --dry-run --root /mnt/target --repo-dir /etc/quarry.d install base
```

Quarry reads the `.repo` files in the given directory and fetches fresh
indexes for this command. It keeps those indexes in memory, separate from
the target's repository settings and cached indexes. All enabled repositories
must be available. `--repo-dir` is only for `install`, cannot be combined with
`--repo`, and should be used only with trusted repository definitions.

When two repositories have a package of the same name, the first one wins, even
for a versioned request; a later repository cannot shadow the first copy.

### Repositories that a helper fills

A repository can offer packages that are only made when somebody wants them, out of another
distribution's. [Programs from other distributions](foreign.md) works like that. Two more keys
in its `.repo` file, which belong together, say so:

```
url = file:///var/lib/quarry-debian/repo
foreign = debian
helper = /usr/lib/quarry/debian/helper.py
```

`foreign = debian` gives this repository all names that begin with `debian-`, and no others.
`helper` is run as root with

* `sync`, when the indexes are refreshed: it puts packages for what has a newer version
  into the directory;
* `prepare NAME…`, before such a name or a `.deb` file is installed: the same, for the names
  (without `debian-`) and for the full paths of files. `requested` in the directory says
  what the files are called;
* `clean`, after an installation: packages that are installed are no longer needed.

It is run only on the running system: not with `--root`, and not for `--dry-run`. It also runs
for `quarry sync` and the index refresh of `quarry upgrade`; `--repo` and `--repo-dir` skip
`sync` and `prepare`. `prepare` runs with `--download-only` too, while `clean` waits for an
actual installation. If `prepare` fails, nothing is installed; a failed `sync` still refreshes
the other repositories.

Quarry trusts such a repository less than others. Whatever its index or its packages say, they
have no install script, no setuid or setgid file and nothing that others can write to; they cannot
provide, replace or conflict with a name outside their own; and they have no file in places that the
system starts something from, or where Andesite's own libraries are. `src/quarry/foreign.c`
is the list. Where such a package and one of Andesite's own have the same file, that is no conflict:
Andesite's file is the one that stays, also when its package comes later. If that package is
removed again, its file is left for the other one, which gets its own back when it is reinstalled.

## Trust

The index `andesite.db` is signed with Ed25519 (`andesite.db.sig`) and carries
the SHA-256 checksum and size of every package. A package from that index which
does not match is not opened. Each file is checked again, while it is unpacked,
against the manifest in its package. An index also has a serial number:
named repositories refuse an index older than the cached index for that
repository. The one-off `--repo` and `--repo-dir` options do not perform this
rollback check.

A bare local package (`quarry install ./x.qpk`) does not come from a signed
index: its own manifest is not proof of its origin. Likewise, an unsigned
index accepted via `--allow-unsigned` or `signature = optional` offers no
authentication of the publisher. Use signed repositories for ordinary
installs, and only install a local file from a source you trust.

An archive is treated as hostile input: paths with `..`, files installed beneath
a link or file of the same package, hard links to files outside the package,
device nodes and anything that is not in the manifest are refused. Access to
files in the target goes through `openat2(RESOLVE_IN_ROOT)`, so with `--root`
even absolute symlinks inside the target cannot lead out of it.

## Resolving

There is one version of each package per repository, so quarry does not search.
It starts with the installed set, adds what was asked for, and repairs until
nothing changes: missing dependencies are added, `replaces` is honoured, and an
installed package that would lose a dependency is upgraded, or the operation is
refused.

Packages record the shared library names (sonames) they provide and need. If a
new program needs `libssl.so.3` and an installed dependency only supplies
`libssl.so.1`, quarry looks for an upgrade of that dependency. This also works
when you upgrade just the program. If another installed program would lose
`libssl.so.1`, quarry looks for a newer build of that program too. It refuses
the operation before changing any packages if it would leave a new package
without a required library, take one away from an installed program or break
a version constraint you requested.

Version numbers compare piecewise: numbers as numbers, letters as text, a number
is newer than a letter, `~` sorts before everything, and `alpha`, `beta`, `pre`,
`rc` and `dev` mark versions before the release (`1.0rc1 < 1.0 < 1.0a`).

## Surviving a crash

Everything is downloaded and checked, and file conflicts are detected, before
any installed file changes. Then, package by package:

1. The new record is written to `/var/lib/quarry/journal/`.
2. All files are unpacked under unpredictable temporary names
   (`.quarry-<16 hex digits>~N`) beside their destinations. The running system
   does not notice.
3. The disk is synced and `journal/plan` is written. This is the point of no return.
4. Files are renamed into place, files of the old version removed, and the
   record moves to `/var/lib/quarry/installed/<name>/`.

If the machine stops before step 3, the next run deletes the temporary files,
removes any empty directories that staging created, and restores directory
modes it changed; if after, it repeats step 4. Install scripts run at the end of
the operation from a list in `/var/lib/quarry/pending`, and triggers (programs
in `/usr/lib/quarry/triggers`) run after them from `/var/lib/quarry/changed`;
both lists survive a crash. An interrupted removal is finished by the next
changing command. `tests/quarry` kills quarry at every one of these points and
checks the result.

Ctrl-C stops after the current package, never within one. A signal during the
install scripts leaves the remaining scripts (including an interrupted one) and
the triggers for the next changing command.

quarry itself is linked statically: it works while the C library is replaced, or
broken.

## Source

`src/quarry`, C11, plus Monocypher for Ed25519 in `vendor/`. Run its tests with
`tests/quarry/run.sh`, which builds and runs them once plainly and once with
AddressSanitizer and UndefinedBehaviorSanitizer.
