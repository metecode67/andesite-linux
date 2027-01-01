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
if [[ ! -f "$repo/andesite.db" || -L "$repo/andesite.db" || ! -s "$repo/andesite.db" ]]; then
    reason='missing, empty or non-regular package index'
elif [[ ! -f "$repo/.seed-built" || -L "$repo/.seed-built" ]]; then
    reason='missing or non-regular seed marker'
elif [[ -s "$repo/.seed-built" ]]; then
    reason='seed-built marker is nonempty'
elif tools/buildall --dry-run | awk -v show="$require" '
       show { print }
       $1 != "ok" || NF != 3 { need++ }
       $2 == "base-devel" { base = 1 }
       END {
           if (!base || need)
               printf "Package cache plan: base-devel=%s, noncurrent or malformed rows=%d\n", (base ? "present" : "missing"), need > "/dev/stderr"
           exit (!base || need)
       }
   '; then
    echo 'Package cache ready: verified seed-free plan' >&2 || :
    echo 'ready=true'
    exit 0
else
    # Capture both statuses immediately; successful-looking rows do not
    # excuse a planner failure. Keep the stdout step-output protocol exact.
    status=("${PIPESTATUS[@]}")
    if (( status[0] != 0 )); then
        reason="dry-run planner failed (exit ${status[0]})"
    else
        reason='dry-run plan incomplete or invalid'
    fi
fi

printf 'Package cache not ready: %s\n' "$reason" >&2 || :
echo 'ready=false'
if (( require )); then
    echo '::error::image requires a regular package index, an empty regular .seed-built marker, and a current plan including base-devel' >&2
    exit 1
fi
