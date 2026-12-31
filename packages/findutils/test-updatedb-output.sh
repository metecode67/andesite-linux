#!/bin/sh
# Exercise the built updatedb and locate without touching the system database.
set -eu
build=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/tree"
touch "$tmp/tree/index-me.txt"
cd "$tmp"

build_db() {
    BINDIR="$build/find" LIBEXECDIR="$build/locate" \
        "$build/locate/updatedb" --localpaths="$tmp/tree" --prunepaths= --output="$1"
    test -s "$1"
    case "$1" in
        -*) db=./$1 ;;
        *) db=$1 ;;
    esac
    test "$("$build/locate/locate" -d "$db" index-me.txt)" = "$tmp/tree/index-me.txt"
    test ! -e "${1}.n"
}

# Ordinary names must keep working.
build_db ordinary.db
build_db "$tmp/absolute  archive"

# Whitespace and literal glob characters must not turn into cleanup paths.
printf 'keep me\n' >database
printf 'keep me\n' >archive.n
printf 'keep me\n' >literala.db.n
build_db 'database  archive'
build_db 'literal[abc].db'
for file in database archive.n literala.db.n; do
    test "$(cat "$file")" = 'keep me'
done
# A relative database name beginning with a hyphen is not an option to rm/mv.
build_db '-private.db'

# Empty output is an invalid database name, not the local file .n.
printf 'keep me\n' >.n
if BINDIR="$build/find" LIBEXECDIR="$build/locate" \
        "$build/locate/updatedb" --localpaths="$tmp/tree" --prunepaths= --output=; then
    echo "updatedb accepted an empty output filename" >&2
    exit 1
fi
test "$(cat .n)" = 'keep me'
