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

Compare private distribution trees, a shared library prefix, and local
trees with a common launch and desktop interface. Test actual packages
before recommending a default. A process must run directly under the
host kernel, with no guest init, namespaces or separate OS installation.
