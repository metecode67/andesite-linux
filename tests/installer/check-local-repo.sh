#!/bin/bash
# Check the installer's repository preflight without mounting or writing a disk.
set -euo pipefail
top=$(cd "$(dirname "$0")/../.." && pwd)
binary=$1
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
export ANDESITE_INSTALL_LIB=$top/src/installer
# shellcheck disable=SC1091
. "$ANDESITE_INSTALL_LIB/andesite-install"

# Use an isolated test key with the same Quarry verifier the live system uses.
"$binary" keygen "$scratch/secret" "$scratch/public" >/dev/null
quarry() { "$binary" --key "$scratch/public" "$@"; }
check_fails() {
	local message
	if message=$(check_profile minimal verify); then
		echo "accepted an unusable repository, expected: $1" >&2; return 1
	fi
	[[ $message == *"$1"* ]] || { echo "unexpected diagnostic: $message" >&2; return 1; }
}
repo="$scratch/local packages"
mkdir -p "$repo"
REPO=$repo
index=$repo/andesite.db
check_fails 'cannot read local package index:'
awk '{sub(/#.*/, ""); for (i = 1; i <= NF; i++) print "name = " $i}' "$LIB/profiles/minimal" >"$index"
check_fails 'cannot read local package index signature:'
"$binary" sign "$scratch/secret" "$index" "$index.sig"
check_profile minimal verify
REPO=file://$repo
check_profile minimal verify
[[ $REPO == "$repo" ]]
printf '\n' >>"$index"
check_fails 'cannot verify local package index signature:'
sed -i '/^name = linux$/d' "$index"
"$binary" sign "$scratch/secret" "$index" "$index.sig"
check_fails 'lacks linux for the minimal profile'

# A supported remote URL is intentionally deferred, not mistaken for a path.
REPO=https://example.invalid/andesite
check_profile minimal verify
REPO=ftp://example.invalid/andesite
check_fails 'REPO must be'
echo "Installer local repository checks passed"
