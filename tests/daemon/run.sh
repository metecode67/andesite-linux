#!/bin/sh
# Build andesited with sanitizers and test it. Needs root, meson, GLib, libudev, dbus-daemon,
# Python with its D-Bus and GObject bindings, and the shadow tools.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
out=${ANDESITE_BUILD:-$top/build}/test/shell
[ -f "$out/build.ninja" ] || meson setup "$out" "$top/src/shell" -Ddesktop=false -Db_sanitize=address,undefined -Db_lundef=false >/dev/null
ninja -C "$out" >/dev/null
make -s -C "$top" host >/dev/null
ANDESITED=$out/daemon/andesited exec python3 -B "$top/tests/daemon/test_andesited.py" "$@"
