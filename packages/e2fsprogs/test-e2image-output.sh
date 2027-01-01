#!/bin/sh
# Only exercise regular files inside the temporary directory.
set -eu
export LC_ALL=C
tool=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

bzip2 -dc "$2" >"$tmp/input"
reject() {
	if "$tool" "$@" >"$tmp/log" 2>&1; then
		echo "e2image unexpectedly accepted: $*" >&2
		return 1
	fi
	grep -Fq "The $option option only supported in raw mode" "$tmp/log" || {
		cat "$tmp/log" >&2
		return 1
	}
}

for format in metadata qcow2; do
	set --
	if [ "$format" = qcow2 ]; then set -- -Q; fi
	"$tool" "$@" "$tmp/input" "$tmp/reference"
	test -s "$tmp/reference"
	for option in -c -p; do
		cp "$tmp/reference" "$tmp/existing"
		reject "$@" "$option" "$tmp/input" "$tmp/existing"
		cmp "$tmp/reference" "$tmp/existing"
		reject "$@" "$option" "$tmp/input" "$tmp/missing"
		test ! -e "$tmp/missing"
	done
done

# Both options still work when the destination is a raw image.
"$tool" -r "$tmp/input" "$tmp/raw"
"$tool" -rp "$tmp/input" "$tmp/copy"
test -s "$tmp/raw"
cmp "$tmp/raw" "$tmp/copy"
"$tool" -rc "$tmp/input" "$tmp/copy"
cmp "$tmp/raw" "$tmp/copy"
