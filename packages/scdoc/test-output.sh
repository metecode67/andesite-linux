#!/bin/sh
# A full output filesystem must not look like a successfully generated manual.
set -eu
scdoc=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
test -c /dev/full

expect_write_error() {
    if "$scdoc" "$@" >/dev/full 2>"$tmp/error"; then
        echo "scdoc reported success writing to /dev/full" >&2
        exit 1
    fi
    grep -Fq 'write error on standard output' "$tmp/error"
}

printf 'PROBE(1)\n\noutput marker\n' >"$tmp/short"
{
    cat "$tmp/short"
    awk 'BEGIN { for (i = 0; i < 1500; i++) print "Long enough to flush the output buffer many times." }'
} >"$tmp/long"

# On the packaged musl version this fixture fills the buffer on the final
# write: fclose succeeds, but the stream already has a write error.
{
    cat "$tmp/short"
    awk 'BEGIN { for (i = 0; i < 815; i++) printf "x"; print "" }'
} >"$tmp/boundary"

for input in "$tmp/short" "$tmp/boundary" "$tmp/long"; do
    "$scdoc" <"$input" >"$tmp/good"
    grep -Fxq 'output marker' "$tmp/good"
    expect_write_error <"$input"
done

"$scdoc" -v >/dev/null
expect_write_error -v
