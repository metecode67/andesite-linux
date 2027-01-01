#!/bin/sh
# Zip's paired bsdunzip must actually verify ordinary and Zip64 archives.
set -eu
zip=$(realpath "$1")
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT HUP INT TERM
cd "$scratch"
printf 'archive verification fixture\n' > payload
for mode in ordinary zip64; do
    if [ "$mode" = zip64 ]; then
        # Force the format on a tiny file; no multi-gigabyte fixture.
        "$zip" -0 -fz -T "$mode.zip" payload
        # The local header needs ZIP specification 4.5 (ZIP64).
        test "$(od -An -j4 -N2 -tu1 "$mode.zip" | awk '{print $1, $2}')" = "45 0"
    else
        "$zip" -0 -T "$mode.zip" payload
    fi
    unzip -p "$mode.zip" payload | cmp payload -
done

# Damage the first stored data byte, not a header.  A successful version
# handshake must not bypass the real CRC/integrity check.
cp zip64.zip corrupt.zip
# The ZIP local header has little-endian filename and extra-field lengths.
read -r name_lo name_hi extra_lo extra_hi <<EOF
$(od -An -j26 -N4 -tu1 corrupt.zip)
EOF
offset=$((30 + name_lo + 256 * name_hi + extra_lo + 256 * extra_hi))
printf X | dd of=corrupt.zip bs=1 seek="$offset" conv=notrunc status=none
if "$zip" -T corrupt.zip > verify.log 2>&1; then
    echo 'corrupt archive passed zip -T' >&2
    exit 1
fi
grep -Fq 'checksum error' verify.log
