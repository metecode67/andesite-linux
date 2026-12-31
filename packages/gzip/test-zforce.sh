#!/bin/sh
# Exercise the generated zforce against the just-built gzip.
set -eu
export LC_ALL=C
build=$(pwd)
PATH="$build:$PATH"
export PATH
real_mv=$(command -v mv)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"

expect_status() {
    want=$1
    shift
    got=0
    "$build/zforce" "$@" >stdout 2>stderr || got=$?
    if [ "$got" != "$want" ]; then
        printf 'zforce %s: expected status %s, got %s\n' "$*" "$want" "$got" >&2
        cat stdout stderr >&2
        exit 1
    fi
}
fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

printf 'compressed file\n' | gzip -c >compressed
printf 'existing file\n' >sentinel
cp compressed upload
cp sentinel upload.gz
expect_status 1 upload
cmp compressed upload
cmp sentinel upload.gz

# The destination is the exact .gz name, not a target directory.
mkdir directory.gz
cp sentinel directory.gz/keep
cp compressed directory
expect_status 1 directory
cmp compressed directory
cmp sentinel directory.gz/keep
[ ! -e directory.gz/directory ] || fail 'Moved input into existing directory'

ln -s missing dangling.gz
cp compressed dangling
expect_status 1 dangling
cmp compressed dangling
[ "$(readlink dangling.gz)" = missing ] || fail 'Replaced dangling symlink'
[ ! -e missing ] || fail 'Wrote through dangling symlink'

ln -s directory.gz dirlink.gz
cp compressed dirlink
expect_status 1 dirlink
cmp compressed dirlink
[ "$(readlink dirlink.gz)" = directory.gz ] || fail 'Replaced directory symlink'
[ ! -e directory.gz/dirlink ] || fail 'Moved input through directory symlink'

# Emulate a competing writer arriving just before the real rename.
# A shell existence check before calling mv would not protect this file.
mkdir mock
cat >mock/mv <<'SH'
#!/bin/sh
set -eu
printf 'competing writer\n' >race.gz
exec "$REAL_MV" "$@"
SH
chmod +x mock/mv
cp compressed race
printf 'competing writer\n' >expected
PATH="$tmp/mock:$PATH" REAL_MV="$real_mv" expect_status 1 race
cmp compressed race
cmp expected race.gz

# A failed operand does not prevent subsequent files from being renamed.
cp compressed later
expect_status 1 upload later
cmp compressed upload
cmp sentinel upload.gz
[ ! -e later ] || fail 'Did not rename subsequent input'
cmp compressed later.gz

cp compressed ./-payload
expect_status 0 -payload
[ ! -e ./-payload ] || fail 'Did not rename leading-dash input'
cmp compressed ./-payload.gz
expect_status 0 ./-payload.gz
cmp compressed ./-payload.gz
[ ! -e ./-payload.gz.gz ] || fail 'Renamed already suffixed input'

cp sentinel ordinary
expect_status 0 ordinary
cmp sentinel ordinary
[ ! -e ordinary.gz ] || fail 'Renamed non-compressed input'
expect_status 1 absent
[ ! -e absent.gz ] || fail 'Created destination for missing input'
printf '%s\n' 'zforce: all rename and collision cases passed'
