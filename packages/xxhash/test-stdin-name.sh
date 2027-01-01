#!/bin/sh
# A file name must round-trip through xxhsum's generated checksum manifest.
set -eu
xxhsum=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"

printf 'file content\n' >stdin
printf 'another file\n' >other
printf 'stdin\nother\n' >list

for algo in 0 1 2 3; do
    for fmt in '' --tag; do
        # Direct filenames and --files-from share the same output format.
        "$xxhsum" "-H$algo" ${fmt:+"$fmt"} stdin other >direct
        "$xxhsum" "-H$algo" ${fmt:+"$fmt"} --files-from list >listed
        "$xxhsum" "-H$algo" ${fmt:+"$fmt"} ./stdin other >explicit
        cmp direct listed
        cmp direct explicit
        "$xxhsum" -c direct </dev/null
        "$xxhsum" -c listed </dev/null
        "$xxhsum" -c - <direct

        # A changed file must fail even if standard input contains its old data.
        cp stdin old
        printf 'changed file\n' >stdin
        if "$xxhsum" -c direct <old; then
            echo "xxhsum checked stdin instead of the named file" >&2
            exit 1
        fi
        mv old stdin

        # Actual stream hashes still use the reserved name, even when a
        # regular file by that name exists in the working directory.
        printf 'data from a pipeline\n' >stream
        "$xxhsum" "-H$algo" ${fmt:+"$fmt"} - <stream >manifest
        "$xxhsum" "-H$algo" ${fmt:+"$fmt"} <stream >implicit
        cmp manifest implicit
        "$xxhsum" -c manifest <stream
    done
done
