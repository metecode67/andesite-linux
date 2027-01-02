# Native applications from other distributions

Design in progress. This series must remain optional. No foreign package
owns a path in the host system, and no foreign maintainer script runs.
The compatibility program runs as the desktop user. It does not provide
a security boundary. An application can read, write and send the user's
files and use their session bus.

## Constraints

Andesite's musl installs `/usr/lib/ld-musl-x86_64.so.1`. The kernel
looks for the interpreter named in an ELF file before it starts the
program. `/lib64` links to `usr/lib`, where the usual x86-64 glibc loader
is missing. Both labwc and wlroots disable Xwayland. A working library
lookup alone cannot provide an X server.

The [Bedrock path model](https://bedrocklinux.org/0.7/concepts-and-terminology.html)
suggests three roles. Keep libraries and package data local to their
distribution. Share home, devices, sockets and host identity globally.
Provide cross-distribution access through explicit command and desktop
entries. [Bedrock userland](https://github.com/bedrocklinux/bedrocklinux-userland)
uses GPL-2.0. Andesite's own code is MIT. Use the ideas only and write
the implementation independently.

## Launch experiment and choice

Use a mix. Keep one private dependency tree per distribution per user.
Launch with that tree's interpreter and explicit library paths, and export
selected names to Start and the terminal. Use the host kernel and session
directly. No mount, guest init, namespace, or second operating system.

I checked the 1.0-test1 ISO against the release SHA-256 and extracted its
SquashFS. I verified Debian trixie's InRelease, the amd64 main Packages.xz
digest and each package digest. Extract git, htop, jq, libc6, libgcc-s1,
libpcre2-8-0, zlib1g, libncursesw6, libtinfo6, libjq1 and libonig5 into
one sample directory without scripts. Run
`python3 tests/cross/compare.py ISO_ROOT SAMPLE`. It starts the ISO's
musl loader and env on the host, rejects libraries outside the sample,
then times 20 warm --version calls after one warmup. Medians in ms on
this x86-64 worker follow.

| Lookup prototype | git | htop | jq | Executables and loaded libraries |
| --- | ---: | ---: | ---: | ---: |
| Local tree | 2.898 | 2.099 | 2.037 | 9,984,472 bytes |
| Common libraries and binaries in a flat staging directory | 2.588 | 2.019 | 1.997 | 9,984,472 bytes |
| Local tree with shared command links and session paths | 1.500 | 2.124 | 1.540 | 9,984,472 bytes |

All three managed 3/3. These are lookup prototypes on one distribution,
without a full path translator or the production dispatcher. The small
timing differences do not establish a speed advantage. The byte count
excludes data, directory entries, links and package metadata. A second
tree duplicates libraries. A flat install already collides with the ISO's
libz.so.1, libgcc_s.so.1, libncursesw.so.6 and libpcre2-8.so.0. Resolving
those globally on every upgrade risks breaking native apps. Complete local
path views could fix hard-coded /usr paths but need privileged setup or
filesystem interposition. Accept that some programs with fixed paths fail
in exchange for unprivileged installation and no work at login.
