#!/bin/sh
# A valid option reaches the bus and fails with 1; bad input must fail with 2
# before trying to send anything. Never contact a user's actual session bus.
set -eu
export DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null
notify=$1

expect_status() {
    want=$1
    shift
    got=0
    "$notify" "$@" title >/dev/null 2>&1 || got=$?
    if [ "$got" != "$want" ]; then
        echo "notify-send $*: expected status $want, got $got" >&2
        exit 1
    fi
}

for id in '' invalid 12oops -1 4294967296 99999999999999999999; do
    expect_status 2 -r "$id"
done
for ms in '' invalid 10ms -2 2147483648 99999999999999999999; do
    expect_status 2 -t "$ms"
done
expect_status 1 -r 0 -t -1
expect_status 1 -r 42 -t 0
expect_status 1 -r 4294967295 -t 2147483647

for hint in 'no-separators' 'int::1' 'double:x:2' 'int:x:' 'int:x:12abc' \
            'int:x:-2147483649' 'int:x:2147483648' 'byte:x:-1' 'byte:x:256' \
            'byte:x:0x1ff' 'boolean:transient:' 'boolean:transient:tr ue' 'boolean:x:1x'; do
    expect_status 2 -h "$hint"
done
expect_status 1 -h 'int:x:-2147483648' -h 'int:y:2147483647' -h 'byte:x:0xff'
expect_status 1 -h 'boolean:transient:TRUE' -h 'boolean:resident:1' -h 'string:body:a:b'

# Validate every input before connecting even when its key is repeated.
expect_status 2 -h 'boolean:transient:bad' -h 'boolean:transient:true'
# Preserve the input limit (count submitted hints, not just unique keys).
set --
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16; do
    set -- "$@" -h "int:limit:$i"
done
expect_status 1 "$@"
expect_status 2 "$@" -h 'int:limit:17'
