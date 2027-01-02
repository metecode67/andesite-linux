# Andesite Linux: architecture

Andesite Linux is an independent distribution: its own packages, binaries, build
scripts and package manager are compiled from upstream source by the tools in
this repository. It can also run programs packaged by another distribution in an
optional layer, described in [foreign.md](foreign.md).

| Area            | Choice |
|-----------------|--------|
| C library       | musl |
| Toolchain       | GCC + binutils, target `x86_64-andesite-linux-musl` |
| Kernel          | Linux 6.18 LTS |
| Init/services   | dinit (dependency based, supervised) |
| Device manager  | eudev |
| Package manager | `quarry` (written for Andesite, in C) |
| Package build   | `tools/mkpkg` (clean chroot per package, offline except `options=(net)`) |
| Boot loader     | GRUB, BIOS and UEFI |
| Desktop         | Andesite Shell on labwc (Wayland), foot and optional sway |
| Installer       | `andesite-install` |

## Build stages

1. **stage0** (`bootstrap/`): a cross toolchain built with the host compiler,
   in `build/stage0` (sysroot `build/stage0/sysroot`).
2. **stage1** (`bootstrap/`): a small root in `build/stage1`, mostly
   cross-compiled with stage0; a few tools, including Perl, bison, flex,
   pkgconf and sed, are built inside it with its own compiler. It has musl,
   kernel headers, binutils, gcc/g++, make, bash, coreutils, findutils, grep,
   sed, gawk, diffutils, patch, tar, gzip, bzip2, xz, zstd, m4, bison, flex,
   pkgconf and perl. It is a seed and never ships.
3. **packages** (`packages/*`): every package of Andesite itself is built
   *natively* in a chroot by `tools/mkpkg`; the host compiler never touches a
   shipped binary. Networking is off during the build unless the recipe declares
   `options=(net)`. Optional programs packaged by another distribution are
   converted separately, not built here; see [foreign.md](foreign.md).
4. **images** (`image/`): `quarry --root` assembles a root file system from the
   repository, which becomes the live ISO.

## Tree

```
distro.conf            identity, flags
Makefile               entry point: make bootstrap | packages | iso | test
bootstrap/             stage0 and stage1
tools/                 mkpkg, fetch, buildall, mkrepo, mksources, lint,
                       check-releases and lib/andesite.py
src/quarry/            package manager
src/installer/         andesite-install
src/debian/            helper for packages from other distributions
src/shell/             desktop shell, session, apps and system service
src/splash/            boot splash
packages/<name>/       recipe.sh, install*.sh, patches, files
image/                 live-system files, boot loader files, ISO builder and QEMU launcher
site/                  website
tests/                 unit tests and QEMU boot tests
docs/                  handbook
build/                 all output, git-ignored:
  sources/ stage0/ stage1/ work/ repo/ logs/ images/ host/ test/ release/
```

## Target file system

Merged `/usr`: `/bin`, `/sbin`, `/usr/sbin` -> `/usr/bin`; `/lib`, `/lib64`,
`/usr/lib64` -> `/usr/lib`. Packages install only to the real directories
(`/usr/bin`, `/usr/lib`, `/usr/include`, `/usr/share`, `/etc`, `/var`), never
through a symlink. The `andesite-base` package owns the symlinks and top-level
directories. Configure with `--prefix=/usr --sysconfdir=/etc
--localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin`. Kernel modules are in
`/usr/lib/modules`, services in `/usr/lib/dinit.d` (overrides in `/etc/dinit.d`
and enabled links under `/etc/dinit.d/*.d`). No `.la` files, no info pages
directory index.

## Recipe format

`packages/<name>/recipe.sh` is bash. Here is an annotated example; see also the
[packaged zlib recipe](../packages/zlib/recipe.sh).

```sh
name=zlib
version=1.4
release=1
summary="Compression library"
url="https://zlib.net/"
license="Zlib"
# Sources: URL, name::URL, a file beside the recipe, or tree::path in this repository.
sources=("zlib-$version.tar.gz::https://github.com/madler/zlib/archive/refs/tags/v$version.tar.gz")
sha256=("4331355048e286908260fdbeaa0b8cf75ceaf2907c75855a093a6487c7032aaa")  # one per URL source; none for local or tree:: sources
depends=(musl)            # needed at run time (and present when building)
makedepends=()            # needed only to build; the base toolchain is implicit
provides=() conflicts=() replaces=()
conffiles=()              # installed /etc files whose local edits survive upgrades; zlib has none
options=()                # nostrip, noparallel, nocheck, net (last resort)

prepare() { :; }          # optional; *.patch files beside the recipe are already applied with -p1, in order
build()   { ./configure --prefix=/usr; make -j"$JOBS"; }
check()   { make test; }  # optional; run only with mkpkg --check
package() { make DESTDIR="$PKG" install; }
```

Variables available: `$SRC` (extraction directory; functions start in the
single top-level directory of the first archive or `tree::` directory source,
or in `$SRC`), `$PKG` (destination), `$RECIPE` (recipe directory, read-only),
`$JOBS`, `$TARGET`, plus exported `CFLAGS CXXFLAGS LDFLAGS MAKEFLAGS
SOURCE_DATE_EPOCH`. `/build/meta/distro.conf` is sourced in the build shell.
Functions run under `set -e`. mkpkg strips binaries, drops `.la` files,
compresses man pages and records SONAMEs.

**Subpackages.** `subpackages=(gcc-libs)` plus a function
`package_gcc_libs()` (dashes become underscores) which runs after `package()`
and moves files from `$PKG` to `$SUBPKG`. Optional overrides:
`summary_gcc_libs`, `depends_gcc_libs`, `provides_gcc_libs`,
`conflicts_gcc_libs`, `replaces_gcc_libs`, `conffiles_gcc_libs`. Keep headers
and static libraries in the main package; split only for a real reason, mostly
size.

**install.sh** or **install-<subpackage>.sh** (optional) may define
`post_install`, `post_upgrade <old version>`, `pre_remove` and `post_remove`.
They are POSIX sh and run under `/bin/sh` in the target root. `post_install` and
`post_upgrade` are queued and run after all packages in the operation are in
place; `pre_remove` runs before a package's files are removed and `post_remove`
after. They must work when installing to an image, with no running services.

**Metapackages** have no sources and only `depends`: `base`, `base-devel`,
`desktop`.

## Package format

The archive filename is
`<name>-<version>-<release>.<arch>.qpk`, with every character outside
`[A-Za-z0-9._-]` in each part replaced by `_` (`package_file()` in
`tools/lib/andesite.py`). Names may contain `+` and versions may contain `+`
or `~`: `font-noto-emoji` version `2026.09.24+unicode18_0` release `2` on
`x86_64` is stored as `font-noto-emoji-2026.09.24_unicode18_0-2.x86_64.qpk`.
The real name and version stay in `.PKGINFO` and the index; the index `file`
field holds the sanitized archive filename, and `sha256` carries its hash.

A `.qpk` is a zstd-compressed tar whose first members are `.PKGINFO`
(`key = value`, repeated keys for lists), `.FILES` (tab-separated manifest:
type `d`, `f` or `l`, mode, size, sha256, path, and target for symbolic
links) and, when the package has an install script, `.INSTALL`. The
repository is a directory of packages with an index `andesite.db` and a
detached Ed25519 signature `andesite.db.sig`; the index carries the sha256
of every package.
