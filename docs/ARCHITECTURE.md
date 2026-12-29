# Andesite Linux: architecture

Andesite Linux is an independent distribution. No packages, binaries, build scripts or
package manager come from another distribution: everything is compiled from
upstream source by the tools in this repository.

| Area            | Choice |
|-----------------|--------|
| C library       | musl |
| Toolchain       | GCC + binutils, target `x86_64-andesite-linux-musl` |
| Kernel          | Linux 6.18 LTS |
| Init/services   | dinit (dependency based, supervised) |
| Device manager  | eudev |
| Package manager | `quarry` (written for Andesite, in C) |
| Package build   | `tools/mkpkg` (clean, offline chroot per package) |
| Boot loader     | GRUB, BIOS and UEFI |
| Desktop         | Andesite Shell on labwc (Wayland), foot and optional sway |
| Installer       | `andesite-install` |

## Build stages

1. **stage0** (`bootstrap/`): a cross toolchain built with the host compiler,
   in `build/stage0` (sysroot `build/stage0/sysroot`).
2. **stage1** (`bootstrap/`): a small root in `build/stage1`, cross-compiled
   with stage0. It has musl, kernel headers, binutils, gcc/g++, make, bash,
   busybox or real tools, patch, xz, perl and whatever else is needed to compile
   the first real packages. It is a seed and never ships.
3. **packages** (`packages/*`): every shipped package is built *natively* in a
   chroot by `tools/mkpkg`. The host compiler never touches a shipped binary.
   Networking is off during the build.
4. **images** (`image/`): `quarry --root` assembles a root file system from the
   repository, which becomes the live ISO.

## Tree

```
distro.conf            identity, flags
Makefile               entry point: make bootstrap | packages | iso | test
bootstrap/             stage0 and stage1
tools/                 mkpkg, fetch, buildall, mkrepo
src/quarry/            package manager
src/installer/         andesite-install
packages/<name>/       recipe.sh, install.sh, patches, files
image/                 root file system, initramfs, ISO
tests/                 unit tests and QEMU boot tests
docs/                  handbook
build/                 all output, git-ignored:
  sources/ stage0/ stage1/ work/ repo/ logs/ images/ host/
```

## Target file system

Merged `/usr`: `/bin`, `/sbin`, `/usr/sbin` -> `/usr/bin`; `/lib`, `/lib64`,
`/usr/lib64` -> `/usr/lib`. Packages install only to the real directories
(`/usr/bin`, `/usr/lib`, `/usr/include`, `/usr/share`, `/etc`, `/var`), never
through a symlink. The `andesite-base` package owns the symlinks and top-level
directories. Configure with `--prefix=/usr --sysconfdir=/etc
--localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin`. Kernel modules are in
`/usr/lib/modules`, services in `/usr/lib/dinit.d` (administrator overrides and
enabled links in `/etc/dinit.d`). No `.la` files, no info pages directory index.

## Recipe format

`packages/<name>/recipe.sh` is bash.

```sh
name=zlib
version=1.3.1
release=1
summary="Compression library"
url="https://zlib.net/"
license="Zlib"
sources=("https://zlib.net/zlib-$version.tar.xz")   # "URL" or "file.tar.gz::URL" to rename; a bare name is a file beside the recipe
sha256=("38ef96b8dfe510d42707d9c781877914792541133e1870841463bfa73f883e32")  # one per URL source; none for local files
depends=(musl)            # needed at run time (and present when building)
makedepends=()            # needed only to build; the base toolchain is implicit
provides=() conflicts=() replaces=()
conffiles=(/etc/foo.conf) # kept on upgrade if the administrator changed them
options=()                # nostrip, noparallel, nocheck, net (last resort)

prepare() { :; }          # optional; *.patch files beside the recipe are already applied with -p1, in order
build()   { ./configure --prefix=/usr; make -j"$JOBS"; }
check()   { make test; }  # optional; run only with mkpkg --check
package() { make DESTDIR="$PKG" install; }
```

Variables available: `$SRC` (extraction directory; functions start inside the
single top-level directory of the first archive, or in `$SRC`), `$PKG`
(destination), `$RECIPE` (recipe directory, read-only), `$JOBS`, `$TARGET`, plus
exported `CFLAGS CXXFLAGS LDFLAGS MAKEFLAGS SOURCE_DATE_EPOCH`. Functions run
under `set -e`. mkpkg strips binaries, drops `.la` files, compresses man pages
and records SONAMEs.

**Subpackages.** `subpackages=(gcc-libs)` plus a function
`package_gcc_libs()` (dashes become underscores) which runs after `package()`
and moves files from `$PKG` to `$SUBPKG`. Optional overrides:
`summary_gcc_libs`, `depends_gcc_libs`, `provides_gcc_libs`,
`conffiles_gcc_libs`. Headers and static libraries stay in the main package;
split only for a real reason, mostly size.

**install.sh** (optional) may define `post_install`, `post_upgrade <old
version>`, `pre_remove`, `post_remove`. POSIX sh. They run chrooted in the
target root, and must work when installing to an image, with no running services.

**Metapackages** have no sources and only `depends`: `base`, `base-devel`,
`desktop`.

## Package format

`<name>-<version>-<release>.<arch>.qpk`: a zstd-compressed tar whose first
members are `.PKGINFO` (`key = value`, repeated keys for lists), `.FILES`
(manifest with type, mode, sha256, path) and `.INSTALL`. The repository is a
directory of packages with an index `andesite.db` and a detached Ed25519 signature
`andesite.db.sig`; the index carries the sha256 of every package.
