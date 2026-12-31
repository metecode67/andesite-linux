#!/bin/sh
# Exercise the comparison wrappers built from the upstream archive.
set -eu
build=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
PATH="$build:$PATH"
export PATH
TMPDIR="$tmp/temp"
export TMPDIR
mkdir "$TMPDIR"
ln -s "$build/bzdiff" bzcmp

: >empty
printf 'payload\n' >different
"$build/bzip2" -c empty >empty.bz2
"$build/bzip2" -c different >different.bz2
# Keep the bzip2 header but truncate the first block before any data is output.
head -c 10 different.bz2 >broken.bz2
: >broken

expect() {
    want=$1
    shift
    got=0
    "$@" >out 2>err || got=$?
    if [ "$got" -ne "$want" ]; then
        printf '%s: expected status %d, got %d\n' "$*" "$want" "$got" >&2
        exit 1
    fi
}

for cmd in ./bzcmp "$build/bzdiff"; do
    expect 0 "$cmd" empty
    expect 0 "$cmd" empty empty.bz2
    expect 0 "$cmd" empty.bz2 empty.bz2
    expect 1 "$cmd" empty.bz2 different.bz2

    expect 2 "$cmd" broken
    expect 2 "$cmd" broken.bz2 empty
    expect 2 "$cmd" empty broken.bz2
    expect 2 "$cmd" broken.bz2 empty.bz2
    expect 2 "$cmd" empty.bz2 broken.bz2
done
# A normal short-circuit must not be confused with a decompression error.
dd if=/dev/zero bs=1048576 count=1 2>/dev/null | "$build/bzip2" -c >large.bz2
printf '\000' >prefix
expect 0 ./bzcmp -n1 large.bz2 prefix
expect 1 ./bzcmp large.bz2 different
# A streamed comparison still prints the comparator's normal output.
expect 1 "$build/bzdiff" -u empty.bz2 different.bz2
grep -Fx '+payload' out >/dev/null
# Clean the materialized second archive on failure as well as success.
test -z "$(ls -A "$TMPDIR")"
