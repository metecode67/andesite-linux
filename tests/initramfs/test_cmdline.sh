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
touch modules=wildcard.ko
cat >cmdline <<'EOF'
root=PARTUUID=1234 root init=/sbin/init init live=LABEL=Andesite live
rootflags=x=y rootfstype=btrfs rootdelay=008 rootdelay=invalid
modules=*.ko
cryptdevice=UUID=deadbeef:crypt:discard
rw ro quiet copytoram splash nosplash break console=tty1 console=ttyS0,115200
EOF
parse_cmdline cmdline
[ "$root" = 'PARTUUID=1234' ]
[ "$init" = /sbin/init ]
[ "$live" = 'LABEL=Andesite' ]
[ "$rootflags" = 'x=y' ]
[ "$rootfstype" = btrfs ]
[ "$rootdelay" = 8 ]
[ "$modules" = '*.ko' ]
[ "$cryptdevice" = 'UUID=deadbeef:crypt:discard' ]
[ "$ro" = ro ]
[ "$quiet" = 1 ]
[ "$copytoram" = 1 ]
[ "$splash" = 1 ]
[ "$nosplash" = 1 ]
[ "$break" = premount ]
[ "$serial" = 1 ]
set -- modules=*.ko
[ "$1" = modules=wildcard.ko ]
echo 'root=/dev/sda;>pwned rootdelay=0 console=tty0 break=mount rw' >cmdline
parse_cmdline cmdline
[ "$root" = '/dev/sda;>pwned' ]
[ ! -e pwned ]
[ "$rootdelay" = 0 ]
[ "$break" = mount ]
[ "$ro" = rw ]
[ -z "$serial" ]
