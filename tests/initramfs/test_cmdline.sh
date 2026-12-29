#!/bin/sh
# shellcheck disable=SC2154
# Regression test for the initramfs kernel command-line parser.
set -eu
TOP=$(cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
sed -n '/^parse_cmdline() {$/,/^}$/p' "$TOP/packages/andesite-initramfs/init" >"$TMP/parser"
. "$TMP/parser"
cd "$TMP"
touch wildcard.ko
cat >cmdline <<'EOF'
root=/dev/sda;touch-pwned
rootflags=x=y
modules=*.ko
cryptdevice=UUID=deadbeef:crypt,discard
ro
quiet
copytoram
splash
nosplash
break
break=mount
EOF
parse_cmdline cmdline
[ "$root" = '/dev/sda;touch-pwned' ]
[ "$rootflags" = 'x=y' ]
[ "$modules" = '*.ko' ]
[ "$cryptdevice" = 'UUID=deadbeef:crypt,discard' ]
[ "$ro" = ro ]
[ "$quiet" = 1 ]
[ "$copytoram" = 1 ]
[ "$splash" = 1 ]
[ "$nosplash" = 1 ]
[ "$break" = mount ]
[ ! -e pwned ]
