#!/bin/sh
# Test wl-copy's stdin content detector without a Wayland compositor.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/bin"
ln -s "$(command -v file)" "$tmp/bin/file"

# Look up the libraries separately so a failed lookup stops the test.
# Compiler and linker flags can be several words. Do not expand globs.
wayland_libs=$(pkg-config --libs wayland-client)
set -f
${CC:-cc} ${CPPFLAGS:-} ${CFLAGS:-} -Isrc -x c - -x none build/src/libwl-clipboard.a \
    ${LDFLAGS:-} $wayland_libs -o "$tmp/probe" <<'C'
#include <stdio.h>
#include <stdlib.h>
#include "util/files.h"
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    char *type = infer_mime_type_from_contents(argv[1]);
    puts(type ? type : "(none)");
    free(type);
    return 0;
}
C

expect() {
    actual=$(PATH="$tmp/bin" "$tmp/probe" "$tmp/copied data")
    if [ "$actual" != "$1" ]; then
        echo "expected MIME $1, got $actual" >&2
        exit 1
    fi
}

# The input has no identifying extension, just like a piped selection.
printf '%s\n' 'plain clipboard text' > "$tmp/copied data"
expect text/plain
echo R0lGODlhAQABAIAAAAAAAP///ywAAAAAAQABAAACAUwAOw== | base64 -d > "$tmp/copied data"
expect image/gif

# Preserve upstream's preferred detector when the user supplies it.
printf '%s\n' '#!/bin/sh' 'echo application/x-preferred' > "$tmp/bin/xdg-mime"
chmod +x "$tmp/bin/xdg-mime"
expect application/x-preferred

# A present helper can fail when its desktop-specific backend is unavailable.
printf '%s\n' '#!/bin/sh' 'exit 1' > "$tmp/bin/xdg-mime"
expect image/gif
printf '%s\n' '#!/bin/sh' 'echo' > "$tmp/bin/xdg-mime"
expect image/gif
printf '%s\n' '#!/bin/sh' 'printf application/x-preferred' > "$tmp/bin/xdg-mime"
expect application/x-preferred

rm "$tmp/bin/file" "$tmp/bin/xdg-mime"
expect '(none)'
