#!/bin/sh
# Regression tests for the installed iconv CLI's -o handling. Run as:
# sh packages/musl/test-iconv.sh /path/to/iconv
set -eu
iconv=$1
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT

printf 'data\n' > "$d/expected"
printf 'more\n' > "$d/other"
cp "$d/expected" "$d/input"
ln "$d/input" "$d/hard"
ln -s input "$d/sym"

refused() {
	if "$iconv" -f UTF-8 -t UTF-8 "$@" 2>"$d/error"; then
		printf 'iconv accepted an input as its output: %s\n' "$*" >&2
		return 1
	fi
	grep -q 'input and output are the same file' "$d/error"
	cmp "$d/expected" "$d/input"
}
refused -o "$d/input" "$d/input"
refused -o "$d/hard" "$d/other" "$d/input"
refused -o "$d/input" "$d/sym"
refused -o "$d/input" < "$d/input"
refused -o "$d/sym" "$d/other" - < "$d/input"

# A later input that cannot be checked must not cost the old destination.
cp "$d/expected" "$d/saved"
if "$iconv" -f UTF-8 -t UTF-8 -o "$d/saved" "$d/other" "$d/missing" 2>"$d/error"; then
	printf 'iconv accepted a missing input\n' >&2
	exit 1
fi
grep -q 'missing' "$d/error"
cmp "$d/expected" "$d/saved"

# A regular destination is still truncated; stdin from a pipe and special
# outputs still work as before.
printf 'old trailing bytes\n' > "$d/out"
ln -s out "$d/out-link"
printf 'data\n' | "$iconv" -f UTF-8 -t UTF-8 -o "$d/out-link"
cmp "$d/expected" "$d/out"
test -L "$d/out-link"
cat "$d/expected" "$d/other" > "$d/both"
"$iconv" -f UTF-8 -t UTF-8 -o "$d/new" "$d/input" "$d/other"
cmp "$d/both" "$d/new"
"$iconv" -f UTF-8 -t UTF-8 -o /dev/null "$d/input"
