#!/bin/bash
# Enumerate the manifest's first field just as bootstrap/common.sh fetch does.
set -euo pipefail
# shellcheck source=bootstrap/common.sh
. bootstrap/common.sh

# Whitespace and comments must not hide a source, and an empty/malformed
# manifest must fail the sources job rather than produce a partial success.
awk '
    NF && $1 !~ /^#/ {
        if (NF != 3) {
            print "error: malformed bootstrap source line " NR > "/dev/stderr"
            bad = 1
            exit 1
        }
        print $1
        count++
    }
    END {
        if (!count && !bad)
            print "error: bootstrap sources.list is empty" > "/dev/stderr"
        if (!count || bad) exit 1
    }
' bootstrap/sources.list | while IFS= read -r f; do
    fetch "$f"
done
