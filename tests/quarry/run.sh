#!/bin/sh
# Build quarry for testing and run its tests, plainly and with ASan and UBSan.
set -eu
top=$(cd "$(dirname "$0")/../.." && pwd)
out=${ANDESITE_BUILD:-$top/build}/test
mkdir -p "$out"
for kind in plain sanitized; do
	case $kind in
	plain) flags="-O2 -g -Werror" ;;
	*) flags="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" ;;
	esac
	echo "== $kind"
	make -s -C "$top/src/quarry" O="$out/quarry-$kind" STATIC= CPPFLAGS=-DQUARRY_TEST CFLAGS="$flags" -j4
	QUARRY="$out/quarry-$kind/quarry" python3 -B "$top/tests/quarry/test_quarry.py" "$@"
done
