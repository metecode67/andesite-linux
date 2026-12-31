#!/bin/bash
# Sign the repository index, build both images, and remove the private key on exit.
set -euo pipefail
unset ANDESITE_UNSIGNED
trap 'sudo rm -f keys/andesite.sec' EXIT
if [ "${PUBLISH:-}" = true ]; then
	if [ -z "${SIGNING_KEY:-}" ]; then
		echo "::error::no signing key"
		exit 1
	fi
	.github/scripts/check-key.sh
	(umask 077 && printf '%s\n' "$SIGNING_KEY" | tr -d '\r' >keys/andesite.sec)
else
	unset SIGNING_KEY
	echo "::notice::This test build signs with a key of its own."
	rm keys/andesite.pub
	build/host/bin/quarry keygen keys/andesite.sec keys/andesite.pub
	sudo tools/buildall -p 1 # quarry, which carries the public key
fi
sudo make repo
version=$(. ./distro.conf && echo "$DISTRO_VERSION")
sudo image/build --profile standard -o "build/images/andesite-$version-standard-x86_64.iso"
sudo image/build --profile desktop -o "build/images/andesite-$version-x86_64.iso"
