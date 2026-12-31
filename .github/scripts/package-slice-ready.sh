#!/bin/bash
# Emit a step output, not a cache-hit guess. If the proof is incomplete the
# workflow restores the seed and sources and takes its normal build path.
set -euo pipefail

repo=${ANDESITE_BUILD:-build}/repo
# Every successful builder writes the seed list, even when empty. A missing
# list in a restored cache is not evidence that the self-host pass is done.
if [[ -f "$repo/andesite.db" && ! -L "$repo/andesite.db" && -s "$repo/andesite.db" &&
      -f "$repo/.seed-built" && ! -L "$repo/.seed-built" && ! -s "$repo/.seed-built" ]] &&
   tools/buildall --dry-run | awk '$1 != "ok" || NF != 3 { need = 1 } END { exit (NR == 0 || need) }'; then
    echo 'ready=true'
else
    echo 'ready=false'
fi
