#!/bin/bash
# By default an incomplete cache is a step output: the package slice rebuilds.
# The final image job requires the same proof, but must fail instead of rebuilding.
set -euo pipefail

case "$#:${1-}" in
    0:) require=0 ;;
    1:--require-ready) require=1 ;;
    *) echo "usage: $0 [--require-ready]" >&2; exit 2 ;;
esac

repo=${ANDESITE_BUILD:-build}/repo
# Every successful builder writes the seed list, even when empty. A missing
# list in a restored cache is not evidence that the self-host pass is done.
# The normal first pass explicitly requests base-devel, so require that row
# too; a successful all-recipes plan alone cannot establish that it exists.
if [[ -f "$repo/andesite.db" && ! -L "$repo/andesite.db" && -s "$repo/andesite.db" &&
      -f "$repo/.seed-built" && ! -L "$repo/.seed-built" && ! -s "$repo/.seed-built" ]] &&
   tools/buildall --dry-run | awk -v show="$require" '
       show { print }
       $1 != "ok" || NF != 3 { need = 1 }
       $2 == "base-devel" { base = 1 }
       END { exit (!base || need) }
   '; then
    echo 'ready=true'
else
    echo 'ready=false'
    if (( require )); then
        echo '::error::image requires a regular package index, an empty regular .seed-built marker, and a current plan including base-devel' >&2
        exit 1
    fi
fi
