#!/bin/bash
# SIGNING_KEY has to be the secret half of keys/andesite.pub: installed systems trust nothing else.
set -euo pipefail
how="See docs/releasing.md: Settings, Secrets and variables, Actions, New repository secret."
if [ -z "${SIGNING_KEY:-}" ]; then
	echo "::error::The secret ANDESITE_SIGNING_KEY is missing. $how"
	exit 1
fi
umask 077
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
printf '%s\n' "$SIGNING_KEY" | tr -d '\r' >"$t/key"
echo test >"$t/file"
if ! build/host/bin/quarry sign "$t/key" "$t/file" "$t/sig" 2>/dev/null ||
	! build/host/bin/quarry --key keys/andesite.pub check-signature "$t/file" "$t/sig" >/dev/null 2>&1; then
	echo "::error::The secret ANDESITE_SIGNING_KEY is not the key that belongs to keys/andesite.pub. It has to be everything in the file andesite.sec. $how"
	exit 1
fi
echo "The signing key is right."
