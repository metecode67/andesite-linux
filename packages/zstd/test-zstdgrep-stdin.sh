#!/bin/sh
# Exercise the built zstdgrep and decoder, without needing a system zstdcat.
set -eu
bin=$(cd "${1:-programs}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
ln -s "$bin/zstd" zstdcat
ZCAT=$tmp/zstdcat
export ZCAT

printf '%s\n' skip 'match me' >input
printf '%s\n' 'match me' >patterns
"$bin/zstd" -qc input >input.zst

# The stdin and named-file forms should select the same unprefixed line.
"$bin/zstdgrep" -f patterns <input.zst >actual
cmp patterns actual
"$bin/zstdgrep" -f patterns input.zst >actual
cmp patterns actual

# A valid empty positional pattern must still select every line.
"$bin/zstdgrep" '' <input.zst >actual
cmp input actual

printf '%s\n' absent >patterns
status=0
"$bin/zstdgrep" -f patterns <input.zst >actual || status=$?
test "$status" -eq 1
test ! -s actual

# A grep error must not turn into an ordinary no-match status.
status=0
"$bin/zstdgrep" -f missing <input.zst >actual 2>/dev/null || status=$?
test "$status" -gt 1
