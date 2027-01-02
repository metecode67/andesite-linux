#!/bin/sh
# Exercise the real upstream wrapper and compiled bzip2 with private fake
# pagers. Replace only the fixed /usr/bin PATH prefix in the test copy, so
# the host's more cannot hide the missing-more case.
set -eu
build=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/bin"
sed 's|^PATH="/usr/bin:\$PATH"; export PATH$|export PATH|' "$build/bzmore" >"$tmp/bzmore"
grep -qx 'export PATH' "$tmp/bzmore"
chmod +x "$tmp/bzmore"
ln -s bzmore "$tmp/bzless"
for tool in sed cat dd; do
    ln -s "$(command -v "$tool")" "$tmp/bin/$tool"
done
ln -s "$build/bzip2" "$tmp/bin/bzip2"
# No terminal state changes: only the branch and restoration calls are tested.
cat >"$tmp/bin/stty" <<'EOF'
#!/bin/sh
if test "$1" = -g; then echo fixture-terminal; fi
EOF
chmod +x "$tmp/bin/stty"
cat >"$tmp/bin/less" <<'EOF'
#!/bin/sh
printf '%s mode=%s\n' "${0##*/}" "${LESS_IS_MORE-unset}" >>"$PAGER_LOG"
cat
exit "${PAGER_STATUS:-0}"
EOF
chmod +x "$tmp/bin/less"
cp "$tmp/bin/less" "$tmp/bin/more"
printf 'first line\nsecond line\n' >"$tmp/plain"
"$build/bzip2" -c "$tmp/plain" >"$tmp/- name with spaces.bz2"
cd "$tmp"
export PAGER_LOG=$tmp/log
run() {
    want=$1
    shift
    : >log
    got=0
    PATH="$tmp/bin" LESS_IS_MORE=0 "$@" >out 2>err || got=$?
    test "$got" = "$want" || { printf 'expected %s, got %s\n' "$want" "$got" >&2; cat err >&2; exit 1; }
}
# Existing more wins even when less is installed.
run 0 ./bzmore './- name with spaces.bz2'
grep -qx 'more mode=0' log
{ printf '%s\n' '------> ./- name with spaces.bz2 <------'; cat plain; } >expected
cmp expected out
# bzless never acquires compatibility mode or calls more.
run 0 ./bzless < './- name with spaces.bz2'
grep -qx 'less mode=0' log
cmp plain out
# Pager failure must not try the other pager.
PAGER_STATUS=19; export PAGER_STATUS
run 19 ./bzmore < './- name with spaces.bz2'
grep -qx 'more mode=0' log
test "$(wc -l <log)" = 1
unset PAGER_STATUS
# Standalone bzip2 with no util-linux still has a pager.
rm -- bin/more
run 0 ./bzmore './- name with spaces.bz2'
grep -qx 'less mode=1' log
cmp expected out
run 0 ./bzmore < './- name with spaces.bz2'
grep -qx 'less mode=1' log
cmp plain out
# Fallback does not alter subtype or error propagation for successive calls.
PAGER_STATUS=19; export PAGER_STATUS
run 19 ./bzmore < './- name with spaces.bz2'
grep -qx 'less mode=1' log
unset PAGER_STATUS
run 0 ./bzless < './- name with spaces.bz2'
grep -qx 'less mode=0' log
# A broken install reports a missing pager before starting decompression.
rm -- bin/less
run 1 ./bzmore < './- name with spaces.bz2'
grep -F 'neither more nor less is available' err >/dev/null
test ! -s log
run 1 ./bzless < './- name with spaces.bz2'
grep -F 'less is not available' err >/dev/null
test ! -s log
