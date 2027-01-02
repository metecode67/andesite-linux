# Andesite Linux

An independent Linux distribution, compiled from upstream source. It is not
based on another distribution: the toolchain bootstrap, package manager, package
recipes, init setup, installer and images are all in this repository.

> **Status: in development.** The images build, start, install and run in a
> virtual machine, on BIOS and UEFI. One real computer has been tried so far, see
> [Tested computers](#tested-computers); other hardware is untested. Images to
> download are under
> [Releases](https://github.com/metecode67/andesite-linux/releases). Test builds
> use a temporary package signing key and are for testing only. See the
> [project page](https://metecode67.github.io/andesite-linux/).

![The Andesite desktop with the Start menu open](docs/screenshots/start-menu.jpg)

The same desktop with a menu bar and a dock, a click away in Settings:

![The desktop with a menu bar at the top and a dock, in light colours](docs/screenshots/dock.jpg)

| Area            | Choice |
|-----------------|--------|
| Kernel          | Linux 6.18 LTS |
| C library       | musl |
| Compiler        | GCC and binutils, `x86_64-andesite-linux-musl` |
| Init/services   | dinit |
| Package manager | `quarry`, written for Andesite in C |
| Boot loader     | GRUB, for BIOS and UEFI |
| Desktop         | Andesite's own shell, settings, apps, login screen and installer, on Wayland (labwc, GTK 4) |

## Tested computers

| Computer    | Processor           | Graphics           | Memory | Tried with | Report |
|-------------|---------------------|--------------------|--------|------------|--------|
| Asus X543MA | Intel Celeron N4020 | Intel UHD Graphics | 4 GB   | 1.0-test1  | "Everything is working fine", by its user. Which parts were tried is not known. |

No other computer has been tried. If you try one, share what worked, failed or
was not tested in a [hardware report](https://github.com/metecode67/andesite-linux/issues/new?template=hardware-report.md).

## Applications from other distributions

The current source includes an optional layer for compatible applications from
Debian or Ubuntu, as well as local `.deb` files and Type 2 AppImages from
sources you trust. The programs run with your user account's ordinary access;
this is not a sandbox or a guarantee of compatibility. See
[programs from other distributions](docs/foreign.md) for the supported sources,
setup and limitations.

If you test a foreign application, share the build and package versions and
what actually worked or failed in a
[foreign application report](https://github.com/metecode67/andesite-linux/issues/new?template=foreign-app-report.md).
A program opening is only the first step; describe the task you tried.

## Check a fresh checkout

On Linux with GNU Make, Bash and Python 3.11 or later, run these checks from
the repository root as your normal user:

```sh
make test-image test-installer-ui
```

The image planner tests use a temporary package index. The text installer tests
send keystrokes directly to the dialogs. Neither needs an ISO or a target disk;
these checks do not boot or install the system.

## How it is built

See [Building and testing Andesite](docs/building.md) for local builds and
QEMU tests. Run `tools/buildall --dry-run` to inspect the package plan without
root or downloads. See [packaging](docs/packaging.md) for recipe changes and
[Quarry](docs/quarry.md) for installing and upgrading packages.

1. **stage0**: a cross toolchain is built with the host's compiler.
2. **stage1**: stage0 compiles a small seed system.
3. **packages**: every shipped package is compiled natively in a clean, offline
   chroot by `tools/mkpkg`. The host compiler never touches a shipped binary.
4. **images**: `image/build` uses `quarry --root` to install the live system
   into a root file system from the signed package repository, then packs it
   with `mksquashfs` and builds the ISO with `xorriso`.

The boot tests in `tests/boot/run` start the finished images in QEMU, install
from them with both installers, and use the installed system.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and the recipe
format, [docs/installation.md](docs/installation.md)
for installing, [docs/shell.md](docs/shell.md) for how the desktop fits together,
[docs/accessibility.md](docs/accessibility.md) for where screen reader support stands,
[docs/releasing.md](docs/releasing.md) for publishing a release,
and [CONTRIBUTING.md](CONTRIBUTING.md) for the ground rules.

## Licence

Andesite's own code, build scripts and documentation are under the MIT licence;
see [LICENSE](LICENSE). Packages and patches from upstream keep their own
licences, which every recipe records in its `license` field.
