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
