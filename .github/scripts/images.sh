#!/bin/bash
# Sign the index of build/repo and build the images that are published. The key leaves the disk before anything else runs.
set -euo pipefail
unset ANDESITE_UNSIGNED
trap 'sudo rm -f keys/andesite.sec' EXIT
if [ -n "${SIGNING_KEY:-}" ]; then
	.github/scripts/check-key.sh
	(umask 077 && printf '%s\n' "$SIGNING_KEY" | tr -d '\r' >keys/andesite.sec)
elif [ "${PUBLISH:-}" = true ]; then
	echo "::error::no signing key"
	exit 1
else
	echo "::notice::No signing key: this test build signs with a key of its own."
	rm keys/andesite.pub
	build/host/bin/quarry keygen keys/andesite.sec keys/andesite.pub
	sudo tools/buildall -p 1 # quarry, which carries the public key
fi
sudo make repo
version=$(. ./distro.conf && echo "$DISTRO_VERSION")
sudo image/build --profile standard -o "build/images/andesite-$version-standard-x86_64.iso"
sudo image/build --profile desktop -o "build/images/andesite-$version-x86_64.iso"
