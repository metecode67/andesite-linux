#!/bin/bash
# Publish build/repo as the package repository, which is the release "packages", and
# build/images with build/release as the release $VERSION.
set -euo pipefail
R=$GITHUB_REPOSITORY

retry() {
	local i
	for i in 1 2 3 4; do
		"$@" && return
		echo "try $i of 4 failed: ${*:0:5}" >&2
		sleep $((i * ${RETRY_DELAY:-20}))
	done
	return 1
}
export -f retry

[ -s build/repo/andesite.db.sig ] || { echo "::error::the package index is not signed"; exit 1; }

# --- packages: new files first and the index last, so that every moment has a repository that works
if ! gh api "repos/$R/releases/tags/packages" >/dev/null 2>&1; then
	gh release create packages -R "$R" --target "$GITHUB_SHA" --prerelease --latest=false --title 'Package repository' \
		--notes 'The package files that installed systems download. Nothing here needs to be downloaded by hand: use Software or `quarry install NAME`.'
fi
id=$(gh api "repos/$R/releases/tags/packages" --jq .id)
gh api --paginate "repos/$R/releases/$id/assets?per_page=100" --jq '.[] | "\(.digest)  \(.name)"' | LC_ALL=C sort >there
(cd build/repo && sha256sum ./*.qpk | sed 's|^|sha256:|; s|  \./|  |') | LC_ALL=C sort >here
LC_ALL=C comm -13 there here | sed 's/^[^ ]*  //' >upload
echo "$(wc -l <here) packages, $(wc -l <upload) to upload"
(cd build/repo && xargs -r -n 10 -P 3 bash -c 'retry gh release upload packages -R "$0" --clobber "$@"' "$R" <../../upload)
retry gh release upload packages -R "$R" --clobber build/repo/andesite.db.sig build/repo/andesite.db
sed 's/^[^ ]*  //' here | LC_ALL=C sort >names
sed -n 's/^[^ ]*  \(.*\.qpk\)$/\1/p' there | LC_ALL=C sort | LC_ALL=C comm -23 - names | while read -r old; do
	gh release delete-asset packages "$old" -R "$R" --yes || true
done

# --- the release: a draft until every file is there
rm -f build/images/*.sha256
(cd build/images && sha256sum ./*.iso | sed 's|  \./|  |') >build/release/SHA256SUMS
kind=(--latest)
[ "${TEST_VERSION:-true}" != true ] || kind=(--prerelease --latest=false)
gh release view "$VERSION" -R "$R" >/dev/null 2>&1 ||
	gh release create "$VERSION" -R "$R" --draft --target "$GITHUB_SHA" --title "Andesite Linux $VERSION" --notes-file .github/release-notes.md
for f in build/release/SHA256SUMS build/images/*.iso build/release/andesite-*; do
	retry gh release upload "$VERSION" -R "$R" --clobber "$f"
done
# A draft that was there already may be of an earlier commit; the tag has to be what the images were built from.
gh release edit "$VERSION" -R "$R" --draft=false --target "$GITHUB_SHA" "${kind[@]}"
echo "Published: https://github.com/$R/releases/tag/$VERSION" | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
