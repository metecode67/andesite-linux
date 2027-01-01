#!/bin/bash
# Keep each image's boot-test evidence for upload. The harness reuses its
# working paths (including large scratch disks) when the next image runs.
set -euo pipefail

case ${1:-} in
	desktop) suffix=; requirements=(--require-all) ;;
	standard) suffix=-standard; requirements=() ;;
	*) echo 'usage: boot-image.sh {desktop|standard}' >&2; exit 2 ;;
esac

# Match the filenames written by images.sh.
. ./distro.conf
rc=0
tests/boot/run --expect-profile "$1" "${requirements[@]}" "build/images/andesite-${DISTRO_VERSION}${suffix}-x86_64.iso" || rc=$?

# Move only the test directories. Keep the disk files in their usual location
# for reuse.
if [ -d build/test/boot ]; then
	dest="build/test/boot-results/$1"
	mkdir -p "$dest"
	find build/test/boot -mindepth 1 -maxdepth 1 -type d -exec mv -t "$dest" -- {} +
fi
exit "$rc"
