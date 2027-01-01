#!/bin/sh
# Only exercise regular files inside the temporary directory.
set -eu
export LC_ALL=C
tool=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

bzip2 -dc "$2" >"$tmp/input"
reject() {
	if "$tool" "$@" >"$tmp/log" 2>&1; then
		echo "e2image unexpectedly accepted: $*" >&2
		return 1
	fi
	grep -Fq "The $option option only supported in raw mode" "$tmp/log" || {
		cat "$tmp/log" >&2
		return 1
	}
}

for format in metadata qcow2; do
	set --
	if [ "$format" = qcow2 ]; then set -- -Q; fi
	"$tool" "$@" "$tmp/input" "$tmp/reference"
	test -s "$tmp/reference"
	for option in -c -p; do
		cp "$tmp/reference" "$tmp/existing"
		reject "$@" "$option" "$tmp/input" "$tmp/existing"
		cmp "$tmp/reference" "$tmp/existing"
		reject "$@" "$option" "$tmp/input" "$tmp/missing"
		test ! -e "$tmp/missing"
	done
done

# Both options still work when the destination is a raw image.
"$tool" -r "$tmp/input" "$tmp/raw"
"$tool" -rp "$tmp/input" "$tmp/copy"
test -s "$tmp/raw"
cmp "$tmp/raw" "$tmp/copy"
"$tool" -rc "$tmp/input" "$tmp/copy"
cmp "$tmp/raw" "$tmp/copy"

# A dry run must not damage even a *valid* backup. The metadata writer,
# metadata installer, and QCOW2-to-raw converter cannot report block lists.
reject_preview() {
	status=0
	"$tool" "$@" >"$tmp/plan" 2>"$tmp/error" || status=$?
	if [ "$status" != 1 ] || [ -s "$tmp/plan" ] ||
	   ! grep -Fq -- '-n can only list blocks' "$tmp/error"; then
		echo "expected unsupported dry run: $*" >&2
		cat "$tmp/error" >&2
		return 1
	fi
}

"$tool" "$tmp/input" "$tmp/metadata"
cp "$tmp/metadata" "$tmp/existing"
reject_preview -n "$tmp/input" "$tmp/existing"
cmp "$tmp/metadata" "$tmp/existing"
reject_preview -n "$tmp/input" "$tmp/missing"
test ! -e "$tmp/missing"

# Restore takes its destination first. Never pass the source fixture there.
cp "$tmp/input" "$tmp/restore-target"
reject_preview -nI "$tmp/restore-target" "$tmp/metadata"
cmp "$tmp/input" "$tmp/restore-target"
reject_preview -nI "$tmp/missing" "$tmp/metadata"
test ! -e "$tmp/missing"

# Listing an in-place raw move must not seek or write the report stream,
# or resize the regular file used as both source and target.
"$tool" -ran -O 1048576 "$tmp/restore-target" >"$tmp/plan"
grep -Eq '^Writing block [0-9]+$' "$tmp/plan"
cmp "$tmp/input" "$tmp/restore-target"

# The reference from the QCOW2 pass above is an actual QCOW2 image.
reject_preview -rn "$tmp/reference" "$tmp/existing"
cmp "$tmp/metadata" "$tmp/existing"
reject_preview -rn "$tmp/reference" "$tmp/missing"
test ! -e "$tmp/missing"

# For a new raw file and for QCOW2, zero blocks are omitted. These two
# different writers should predict exactly the same source block numbers.
"$tool" -rn "$tmp/input" "$tmp/missing" >"$tmp/raw.plan"
test ! -e "$tmp/missing"
# The upstream fixture uses 1 KiB filesystem blocks.
blocks=$(( $(wc -c <"$tmp/input") / 1024 ))
awk -v blocks="$blocks" '$1 != "Writing" || $2 != "block" || NF != 3 || $3 !~ /^[0-9]+$/ ||
     $3 >= blocks || (NR > 1 && $3 <= last) { exit 1 }
     { last = $3 }
     END { if (!NR) exit 1 }' "$tmp/raw.plan"
"$tool" -Qn "$tmp/input" "$tmp/missing" >"$tmp/plan"
cmp "$tmp/raw.plan" "$tmp/plan"
test ! -e "$tmp/missing"
cp "$tmp/reference" "$tmp/existing"
"$tool" -Qn "$tmp/input" "$tmp/existing" >"$tmp/plan"
cmp "$tmp/raw.plan" "$tmp/plan"
cmp "$tmp/reference" "$tmp/existing"

# The real raw writer may truncate a trailing hole. A preview may not
# discard a pre-existing suffix (or create even an empty output with -c).
printf 'keep this suffix' >>"$tmp/copy"
"$tool" -rn "$tmp/input" "$tmp/copy" >"$tmp/plan"
test "$(tail -c 16 "$tmp/copy")" = 'keep this suffix'
cp "$tmp/raw" "$tmp/copy"
"$tool" -rcn "$tmp/input" "$tmp/missing" >"$tmp/plan"
test ! -e "$tmp/missing"
test "$(tail -n 1 "$tmp/plan")" = '0 blocks already contained the data to be copied'
sed '$d' "$tmp/plan" >"$tmp/compared"
cmp "$tmp/raw.plan" "$tmp/compared"

# With a raw destination, -c must still see its contents. A matching image
# has no changed blocks. A short target (even partway through a block) must
# not loop at EOF, lose its contents or grow merely because of a preview.
"$tool" -rcn "$tmp/input" "$tmp/copy" >"$tmp/plan"
test "$(wc -l <"$tmp/plan")" -eq 1
grep -Eq '^[1-9][0-9]* blocks already contained' "$tmp/plan"
cmp "$tmp/raw" "$tmp/copy"
head -c 1537 "$tmp/raw" >"$tmp/short"
cp "$tmp/short" "$tmp/existing"
timeout 60 "$tool" -rcn "$tmp/input" "$tmp/short" >"$tmp/plan"
grep -Eq '^Writing block [0-9]+$' "$tmp/plan"
cmp "$tmp/existing" "$tmp/short"
timeout 60 "$tool" -rc "$tmp/input" "$tmp/short" >"$tmp/log"
cmp "$tmp/raw" "$tmp/short"

# An incomplete source block cannot safely be listed as a successful
# preview. Keep the ordinary filesystem fixture in a regular file and
# shorten a copy partway through a known selected 1 KiB block.
"$tool" -Qan "$tmp/input" "$tmp/missing" >"$tmp/all.plan"
last=$(awk '/^Writing block [0-9]+$/ { last = $3 }
            END { if (!last) exit 1; print last }' "$tmp/all.plan")
head -c "$((last * 1024 + 37))" "$tmp/input" >"$tmp/incomplete"
cp "$tmp/incomplete" "$tmp/incomplete.reference"
cp "$tmp/reference" "$tmp/existing"
for option in -ran -Qan; do
	for output in "$tmp/missing" "$tmp/existing"; do
		status=0
		"$tool" "$option" "$tmp/incomplete" "$output" >"$tmp/plan" 2>"$tmp/error" || status=$?
		test "$status" -ne 0
		grep -Fq 'error reading block' "$tmp/error"
		test ! -e "$tmp/missing"
		cmp "$tmp/reference" "$tmp/existing"
		cmp "$tmp/incomplete.reference" "$tmp/incomplete"
	done
done
