#!/bin/bash
# Exercise the real --check entry point on an empty, disposable loop device.
set -euo pipefail
top=$(cd "$(dirname "$0")/../.." && pwd)
export ANDESITE_INSTALL_LIB=$top/src/installer
installer=$ANDESITE_INSTALL_LIB/andesite-install
scratch=$(mktemp -d)
disk=''
cleanup() {
	if [[ -n $disk ]]; then losetup -d "$disk"; fi
	rm -f "$scratch/answers" "$scratch/image"
	rmdir "$scratch"
}
trap cleanup EXIT
truncate -s 8G "$scratch/image"
disk=$(losetup --find --show "$scratch/image")
printf 'MODE=disk\nDISK=%s\nPROFILE=desktop\n' "$disk" >"$scratch/answers"
"$installer" --answers "$scratch/answers" --check
"$installer" --answers - --check --progress <"$scratch/answers"

# An unformatted device cannot be kept as swap.
printf 'MODE=manual\nMOUNTS=%s:swap:keep\nPROFILE=desktop\n' "$disk" >"$scratch/answers"
if output=$("$installer" --answers - --check --progress <"$scratch/answers"); then
	echo "Installer accepted unformatted swap" >&2
	exit 1
fi
[[ $output == "ERROR "*"is not swap"* ]]
[[ $(stat -c %b "$scratch/image") == 0 ]]
