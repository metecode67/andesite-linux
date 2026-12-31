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
for hint in '' bad int int:value int:value: int:value:12x int:value:2147483648 int:value:-2147483649 \
    int:value:99999999999999999999 byte:value: byte:value:-1 byte:value:256 byte:value:300 byte:value:1x \
    boolean:value: boolean:value:yes boolean:value:1 boolean:value:TRUE :value:1 int::1 unknown:value:1 \
    string string:value; do
    expect_status 2 -h "$hint"
done
expect_status 1 -r 0 -t -1
expect_status 1 -r 42 -t 0
expect_status 1 -r 4294967295 -t 2147483647
expect_status 1 -h int:value:0
expect_status 1 -h int:value:-2147483648
expect_status 1 -h int:value:2147483647
expect_status 1 -h byte:value:0
expect_status 1 -h byte:value:255
expect_status 1 -h boolean:value:true
expect_status 1 -h boolean:value:false
expect_status 1 -h string:value:hello
expect_status 1 -h string:value:with:two:colons
expect_status 1 -h string:value:
expect_status 1 -h int:a:1 -h byte:b:255 -h boolean:c:false -h string:d:hello
