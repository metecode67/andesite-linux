#!/bin/sh
# Run the shipped helper with nnn's NUL-separated selection format.
set -eu
plugin=${1:?expected absolute path to splitjoin}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
NNN_SEL=$tmp/selection
NNN_PIPE=
export NNN_SEL NNN_PIPE
join() { printf 'j\n' | "$plugin"; }
select_two() { printf '%s\0%s' "$tmp/$1" "$tmp/$2" > "$NNN_SEL"; }
fail() { printf '%s\n' "$1" >&2; exit 1; }

printf 'original result\n' > wanted
cp wanted piece.out
printf 'part one\n' > piece00
select_two piece00 piece01
if join; then fail "missing piece reported success"; fi
cmp wanted piece.out

rm piece.out
if join; then fail "incomplete join reported success"; fi
[ ! -e piece.out ] || fail "published a partial join"

printf 'part two\n' > piece01
cp wanted piece.out
if join; then fail "overwrote an existing output"; fi
cmp wanted piece.out
rm piece.out
cp wanted symlink-target
ln -s symlink-target piece.out
if join; then fail "followed an output symlink"; fi
[ -L piece.out ] && [ "$(readlink piece.out)" = symlink-target ] || fail "changed the output symlink"
cmp wanted symlink-target
rm piece.out
mkdir piece.out
if join; then fail "used an output directory"; fi
rmdir piece.out

# Even a real write error after processing starts must not publish any prefix.
dd if=/dev/zero of=piece00 bs=1024 count=32 2>/dev/null
if (ulimit -f 8; join); then fail "short write reported success"; fi
[ ! -e piece.out ] || fail "published a short write"

# Selection order determines the basename, sorted order the bytes. Spaces,
# newlines and a leading dash in a real filename cannot split selection records.
name='-parts with
spaces'
printf 'B\0b' > "${name}01"
printf 'A\0a' > "${name}00"
select_two "${name}01" "${name}00"
join
printf 'A\0aB\0b' > expected
cmp -- expected "${name}.out"
set -- ./.nnn-join.*
[ ! -e "$1" ] || fail "left a partial staging directory"
