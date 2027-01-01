#!/bin/sh
# Drive the actual sdiff and diff, with merge choices supplied on standard input.
set -eu
export LC_ALL=C
bin=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"

merge() {
    want=$1
    shift
    got=0
    "$bin/sdiff" --diff-program="$bin/diff" "$@" <choice >screen 2>error || got=$?
    if [ "$got" -ne "$want" ]; then
        printf 'sdiff %s: expected status %s, got %s\n' "$*" "$want" "$got" >&2
        cat error >&2
        exit 1
    fi
}

printf 'left choice\n' >left.expected
printf 'right choice\n' >right.expected
mkdir old new
cp left.expected old/input
cp right.expected new/input
ln new/input right-hard-link
ln -s old/input left-symbolic-link
printf 'l\n' >choice

for dest in old/input new/input right-hard-link left-symbolic-link; do
    merge 2 -o "$dest" old/input new/input
    cmp left.expected old/input
    cmp right.expected new/input
done

# A directory operand expands to the other operand's basename.
merge 2 -o left-symbolic-link old new/input
cmp left.expected old/input
cmp right.expected new/input

# Ordinary destinations are still created or truncated, retaining their links.
merge 1 -o result old/input new/input
cmp left.expected result
printf 'a previous result, longer than the new result\n' >former
ln -s former result-link
printf 'r\n' >choice
merge 1 -o result-link old/input new/input
test -L result-link
cmp right.expected former
merge 0 -o result old/input old/input
cmp left.expected result
