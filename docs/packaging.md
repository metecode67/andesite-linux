# Making packages

A package is a directory `packages/<name>/` with a `recipe.sh`. The format is
defined in [ARCHITECTURE.md](ARCHITECTURE.md); this page is about working with it.
Run commands from the repository root. Paths under `build/` refer to the default
build directory; if you export `ANDESITE_BUILD`, keep that same directory for
all steps, including when running as root (see [building.md](building.md)).

## A new package

1. Write the recipe. Here is the [GNU which recipe](../packages/which/recipe.sh)
   with its checksum left for the next step:

   ```sh
   name=which
   version=2.26
   release=1
   summary="Show the full path of commands"
   url="https://www.gnu.org/software/which/"
   license="GPL-3.0-or-later"
   sources=("https://ftp.gnu.org/gnu/which/which-$version.tar.gz")
   sha256=("")
   depends=(musl)

   build() {
       # which 2.26 has a pre-C23 getopt declaration on musl.
       ./configure --prefix=/usr CFLAGS="$CFLAGS -std=gnu17"
       make
   }
   package() { make DESTDIR="$PKG" install; }
   ```

2. Choose a distinct [source cache name](#sources) first. `tools/fetch --hash which`
   fetches the source (or uses the cached copy) and prints the `sha256` line.
   Compare it with the checksum or signature upstream publishes, then paste it.
   For archives that GitLab generates (`/-/archive/`) the line says `content:…`: it pins
   the files in the archive, because the server packs them differently from time to time.
3. `tools/lint which`
4. `tools/mkpkg --check which` builds it (as root), running `check()` if the
   recipe defines one and does not set `options=(nocheck)`. The log is
   `build/logs/which.log`; heed the warnings.
5. Inspect the package in the selected build directory:

   ```sh
   builddir=${ANDESITE_BUILD:-build}
   tar -I zstd -tvf "$builddir"/repo/which-*.qpk
   ```

   To try the installed executable, the signed local repository must also have
   `andesite-base`, `bash` and their dependencies. Bash supplies `sh`;
   `andesite-base` supplies the `/lib -> usr/lib` link that lets the kernel
   find musl's loader. Use a fresh directory on a filesystem that allows
   execution:

   ```sh
   builddir=${ANDESITE_BUILD:-build}
   testroot=$(mktemp -d) &&
     "$builddir/host/bin/quarry" --root "$testroot" --repo "$builddir/repo" --key keys/andesite.pub \
       --no-scripts install andesite-base bash which &&
     unshare --user --map-root-user chroot "$testroot" /usr/bin/which sh
   ```

   The last command prints the path to `sh` in the test root. If the host
   does not allow unprivileged user namespaces, run the final `chroot` as
   root on a disposable build VM instead. This tests only the installed
   files: `--no-scripts` skips install scripts and triggers. Do not use the
   temporary tree as an installed system.

When you change a recipe without a new version, raise `release`; otherwise
installed systems do not see an upgrade.

## Sources

| Entry in `sources` | Meaning |
|--------------------|---------|
| `https://…/foo-1.0.tar.gz` | downloaded to `build/sources`, unpacked in `$SRC` |
| `foo-1.0.tar.gz::https://…/v1.0.tar.gz` | the same, saved under a clear name |
| `foo.conf` | a file beside the recipe, copied to `$SRC` |
| `tree::src/quarry` | a file or directory of this repository, copied to `$SRC/<name>`; a directory source becomes the working directory unless an earlier archive set it |

Remote sources share the same `build/sources` directory across all recipes. Give
archives with different contents distinct cache filenames using `NAME::URL`,
even if their upstream URLs are different. Do this **before** `tools/fetch --hash`:
it reuses an existing file by name and could otherwise print the checksum of a
different project's archive. `tools/lint foo` checks `foo`'s remote filenames
against other recipes as well as within `foo`, and reports conflicting pinned
checksums. The same name and checksum may be shared deliberately. Recipe-local
files and `tree::` sources are not part of this cache.

Cached archives must be regular files. Links to regular files work too. If a
directory, pipe or device occupies an archive's name, `tools/fetch` stops and
leaves it in place. Check the path before moving it or changing the recipe.

For an existing pinned recipe, retry a failed source download with
`tools/fetch PACKAGE` (replace `PACKAGE` with the recipe name). This verifies
against the recipe's pins and reuses valid cached archives. A
`<cache-name>.mismatch` file contains rejected source data kept for diagnosis,
not an accepted cache entry; do not rename it back to the archive's cache name.
`content:unreadable` means the normalized archive content hash could not be
calculated. A timeout or checksum mismatch is not a reason to change the pin.

Use `tools/fetch --hash PACKAGE` only to calculate a candidate checksum for a
new recipe or a deliberate source update whose upstream source you have
independently verified. It skips verification against the recipe's existing
pins; do not use it to accept a failed verification.

`*.patch` files beside the recipe are applied in order with `-p1`. Start each
with a line on what it does and where it comes from.

Source archives are checked as hostile input. Members with an absolute path or
`..`, members that would be written through a symbolic link, relative symbolic
links that escape the source tree, and hard links outside it are refused. Tar
archives also refuse special files (devices and FIFOs) and duplicate symbolic
links. Absolute symbolic links are refused in ZIP archives and preserved in tar
archives (for example kmod's link to `/usr/share/automake`, which points into
the build root).

## Dependencies and providers

Quote version constraints in Bash, for example `depends=('runtime>=2.0')`.
A package with the requested name wins when its version satisfies the
constraint. Otherwise, the tools use the first suitable provider in alphabetical
order by package name, including subpackages.
A bare `provides=(runtime)` satisfies only unversioned requests.
`provides=(runtime=2.1)` satisfies the example even if the provider has
a different version of its own. Use `tools/buildall -n <name>` to see which
recipes will build.

When breaking a build cycle, `tools/buildall` can start a recipe before a
package in `depends` is ready. If the build needs that package even during
bootstrap, list it in `makedepends` too. For example, `less` links against
`ncurses` and its configure script needs the terminal library to run.

## What mkpkg does

* **Root.** An overlay of the installed files of `depends` and `makedepends`,
  with all they depend on, over the build tools. The tools are the packages of
  `base-devel` when `base-devel` and all its dependencies are in `build/repo`,
  and the bootstrap seed `build/stage1` until then (`--seed` forces the seed).
  Apart from the recipe and the build directory, no host file systems are
  visible; `/proc` and `/dev` are fresh mounts, with only standard device nodes
  such as `/dev/null` and `/dev/urandom` bind-mounted.
* **Isolation.** Its own mount, process, IPC and host name namespaces. Without
  `options=(net)`, it also has its own network namespace with only the loopback
  interface, so a build that downloads fails. A recipe with `options=(net)` keeps
  the host network and gets the host's `/etc/resolv.conf`.
* **Tidying.** `/sbin`, `/usr/sbin`, `/lib64` and the other merged directories
  move to the real directories; installing to `/usr/local`, `/build` or an
  unknown top-level directory is an error. `.la` files, `.packlist`,
  `perllocal.pod`, `usr/share/info/dir` and `usr/lib/charset.alias` go; man
  pages are compressed; programs and libraries are stripped
  (`options=(nostrip)` prevents it); upstream licence files named COPYING,
  LICENSE, COPYRIGHT or NOTICE at the top of the unpacked source directory are
  copied to `/usr/share/licenses/<name>` unless the package installs its own.
* **Libraries.** The sonames each file needs are looked up. If the package that
  has one is not among the dependencies, it is added automatically: with a
  warning for another package, and with a log line for a sibling subpackage.
  Declare it in the recipe to be explicit. Needed libraries nobody provides are
  warned about.
* **Reproducibility.** Fixed build paths, `SOURCE_DATE_EPOCH`, sorted members,
  clamped times and root as owner. Building twice gives the same file, as long as
  upstream's build system plays along.

Several `mkpkg` can run at the same time.

When the build directory is on a filesystem that cannot host an OverlayFS
upper layer (for example, another overlay in a container), set
`ANDESITE_OVERLAY_WORK` to an existing directory on a suitable filesystem.
An executable tmpfs works. Each build gets a private directory there for
changes to its root. Sources, built packages and cached dependencies remain
under `ANDESITE_BUILD`. The default uses the regular work directory.

| Option | |
|--------|--|
| `-v`, `--verbose` | show the build output (it is always logged to `build/logs/<name>.log`) |
| `--check` | run `check()` (unless `options=(nocheck)`) |
| `--keep` | keep the work directory and any separate overlay directory |
| `--shell` | a shell in the build root; `bash /build/meta/driver.sh` runs the build (not available for metapackages) |
| `--seed` | build on the stage1 seed even if `base-devel` is packaged |
| `--if-needed` | do nothing if the recipe is already built |
| `--ignore-missing` | go on without dependencies that are not built yet |
| `-j N`, `--jobs N` | build jobs (default `$ANDESITE_JOBS`, or min(4, CPUs)) |
| `-l N`, `--load N` | make's load-average limit (default `$ANDESITE_LOAD`, or 1.5 × CPUs) |

## Building many

`tools/buildall` builds everything that is not up to date, in dependency order
and several at once (two by default); `tools/buildall andesite-shell` builds
that recipe and all it needs; `-n`/`--dry-run` only shows the plan. When several
targets are named, earlier targets and their prerequisites have priority,
including when named by a subpackage or a versioned virtual provide. `-p N` builds
N packages at once, `-l LOAD` starts no further package above that load average,
`--prefer RECIPE` (repeatable, in priority order) tries that exact recipe first
when eligible without adding targets or changing the `--dry-run` plan, `--check`
rebuilds all selected packages and runs `check()`, `--time-limit MINUTES` starts
no further package after that time and exits with status 3 if packages are left
unstarted (a failure takes precedence), and `--self-host` rebuilds packages that
stage1 built after everything else. A recipe is up to date
when its recipe hash and version match the index and every output package matches
its recorded size and SHA-256.
Dependents of a changed library are not rebuilt by themselves:
raise their `release` when a soname changes; `tools/check-releases origin/main`
lists existing packages whose recipe or source tree changed without a higher
version or release.
`tools/mkrepo --check` lists packages with unmet dependencies or needed
libraries, and conflicts between file owners that do not declare a conflict.

Keep the previous `andesite.db` when rebuilding a repository. If its contents
change, the next serial is the current Unix time in seconds or the previous
serial plus one, whichever is greater. This lets clients accept updates even
after a clock correction. An unchanged index keeps its serial.

## Install scripts

`install.sh` (or `install-<subpackage>.sh`) may define `post_install`,
`post_upgrade <old version>`, `pre_remove` and `post_remove`. They are POSIX sh
and run under `/bin/sh` in the target root. `pre_remove` runs before the
package's files are removed and `post_remove` after; `post_install` and
`post_upgrade` are queued and run after all packages of the operation are in
place, then triggers run. They often run while an image is being built: no
service is running then, and when quarry works on a separate root (`--root`, as
image builds do) it sets `QUARRY_OFFLINE=1` and gives scripts a minimal
environment (`PATH`, `HOME`, `LC_ALL`, `TERM`). They must be safe to run twice.
Do not use them for what a file in the package can do.

## Triggers

Caches that depend on files of many packages (schemas, icons, MIME types, fonts)
are not a matter for each package's script. The package with the tool ships
`/usr/lib/quarry/triggers/<name>`:

```
path = usr/share/glib-2.0/schemas/
run = /usr/bin/glib-compile-schemas /usr/share/glib-2.0/schemas
```

After an operation, and after all install scripts, quarry runs each trigger once if
a file below one of its paths was added, changed or removed, or if the trigger
itself is new. `path` may be repeated and names a directory prefix, usually
ending in `/`; a leading `/` is ignored. `run` must be an absolute program path
followed by arguments separated by spaces; it is executed directly, not through
a shell, so quoting is not interpreted. A failure is a warning. When mkpkg
prepares a build root, it also runs the dependencies' `post_install` scripts and
every trigger in that root before the recipe's functions.

Services are files in `/usr/lib/dinit.d`; see [services.md](services.md).

## Signing

On a checkout with neither key, `make host` then the first index update
generates `keys/andesite.sec`, which git ignores, and `keys/andesite.pub`,
which is committed and shipped in the `quarry` package at
`/usr/share/quarry/keys/andesite.pub`. This repository already contains the
public key: without its matching secret an index update stops rather than
replacing it. In your own fork, run `make host`, then
`ANDESITE_NEW_KEY=1 tools/mkrepo` to generate your own pair. `ANDESITE_UNSIGNED=1`
updates the index without signing it and removes any old signature;
`tools/mkrepo --require-signature` exits with an error if the index could not be
signed. Keep a copy of the secret key: with a new one, installed systems reject
updates until they get a package with the new public key.
