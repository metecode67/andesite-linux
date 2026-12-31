#!/bin/sh
# Exercise the same names through both real converters; no installed fonts needed.
set -eu
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir 'fonts.v1'
# Tiny synthetic sfnt: directory plus a single 54-byte head table and padding.
perl -e 'print pack("Nn4a4N3", 0x10000, 1, 16, 0, 0, "head", 0, 28, 54),
               pack("N4nn", 0x10000, 0, 0, 0x5f0f3cf5, 0, 1000), "\0" x 36' >input.ttf
cp input.ttf 'fonts.v1/Family Name'
woff2_compress input.ttf
cp input.woff2 'fonts.v1/Web Family'
woff2_decompress input.woff2

printf 'unrelated font\n' >keep
cp keep fonts.woff2
cp keep fonts.ttf
woff2_compress 'fonts.v1/Family Name'
cmp keep fonts.woff2
cmp input.woff2 'fonts.v1/Family Name.woff2'
woff2_decompress 'fonts.v1/Web Family'
cmp keep fonts.ttf
cmp input.ttf 'fonts.v1/Web Family.ttf'
woff2_info 'fonts.v1/Web Family' >info
grep -Fx 'Processing fonts.v1/Web Family => fonts.v1/Web Family.woff2' info >/dev/null

# './' and a leading dot in the basename are not extensions either.
cp 'fonts.v1/Family Name' Family
woff2_compress ./Family
cmp input.woff2 Family.woff2
cp input.woff2 .Web
woff2_decompress .Web
cmp input.ttf .Web.ttf
