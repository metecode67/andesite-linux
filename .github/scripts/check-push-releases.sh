#!/bin/bash
# Check an actual main update, rather than a possibly stale PR merge preview.
# No checkout, release bump, publishing or other repository mutation here.
set -euo pipefail

if [[ $# != 2 || ! $1 =~ ^[0-9a-f]{40}$ || ! $2 =~ ^[0-9a-f]{40}$ ]]; then
    echo "usage: $0 BEFORE_SHA AFTER_SHA" >&2
    exit 2
fi
before=$1 after=$2
zero=0000000000000000000000000000000000000000

if [[ "$after" == "$zero" ]]; then
    echo "::error::Deleted ref has no after commit to verify" >&2
    exit 2
fi
head=$(git rev-parse --verify HEAD)
if [[ "$head" != "$after" ]]; then
    echo "::error::Expected pushed after commit $after, got $head" >&2
    exit 1
fi
if [[ "$before" == "$zero" ]]; then
    echo "::notice::Initial ref creation: no previous commit, package release comparison not performed"
    exit 0
fi
if ! git cat-file -e "$before^{commit}" 2>/dev/null; then
    echo "::error::Pushed before commit $before is unavailable; cannot check the exact range" >&2
    exit 1
fi

echo "Checking main push $before -> $after"
exec tools/check-releases "$before"
