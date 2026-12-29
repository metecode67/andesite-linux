# Andesite Linux

An independent Linux distribution, compiled from upstream source. It is not
based on another distribution: the toolchain bootstrap, package manager, package
recipes, init setup, installer and images are all in this repository.

> **Status: in development.** Version 1.0 is being built. There is no ISO to
> download yet.

| Area            | Choice |
|-----------------|--------|
| Kernel          | Linux 6.18 LTS |
| C library       | musl |
| Compiler        | GCC and binutils, `x86_64-andesite-linux-musl` |
| Init/services   | dinit |
| Package manager | `quarry`, written for Andesite in C |
| Boot loader     | GRUB, for BIOS and UEFI |
| Desktop         | Andesite Shell on Wayland with labwc and foot, optional sway session |

## Getting started

[Build and test Andesite](docs/building.md) covers host requirements, local
signing keys and QEMU. To inspect the package build order without root or
downloads, run `tools/buildall --dry-run` from the repository root.

- [Package recipes](docs/packaging.md)
- [Quarry commands](docs/quarry.md)
- [Installation](docs/installation.md) and [desktop shortcuts](docs/desktop.md)

## How it is built

1. **stage0**: a cross toolchain is built with the host's compiler.
2. **stage1**: stage0 compiles a small seed system.
3. **packages**: every shipped package is compiled natively in a clean, offline
   chroot by `tools/mkpkg`. The host compiler never touches a shipped binary.
4. **images**: `quarry` assembles the live system and the ISO from the signed
   package repository.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the design and the recipe
format, and [CONTRIBUTING.md](CONTRIBUTING.md) for the ground rules.
