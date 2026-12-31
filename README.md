# Andesite Linux

An independent Linux distribution, compiled from upstream source. It is not
based on another distribution: the toolchain bootstrap, package manager, package
recipes, init setup, installer and images are all in this repository.

> **Status: in development.** The images build, start, install and run in a
> virtual machine, on BIOS and UEFI. Nothing has been tested on a real computer
> yet. Images to download are under
> [Releases](https://github.com/metecode67/andesite-linux/releases). Test builds
> are signed with a temporary package key and are for testing only. See the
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
4. **images**: `quarry` assembles the live system and the ISO from the signed
   package repository.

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
