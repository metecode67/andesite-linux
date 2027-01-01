#!/bin/sh
# Test the generated zmore without relying on the host's choice of pager.
set -eu
unset PAGER LESS_IS_MORE pager_status
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
ln -s "$PWD/gzip" "$tmp/gzip"
ln -s "$(command -v cat)" "$tmp/cat"
printf 'some text\n' | ./gzip -c >"$tmp/one file.gz"

cat >"$tmp/less" <<'EOF'
#!/bin/sh
printf '%s:%s:%s\n' "${0##*/}" "${LESS_IS_MORE-unset}" "$*"
cat
exit "${pager_status:-0}"
EOF
chmod +x "$tmp/less"

check() {
    expected=$1
    shift
    status=0
    PATH="$tmp" ./zmore "$@" >"$tmp/out" || status=$?
    test "$status" -eq "${pager_status:-0}"
    printf '%s\nsome text\n' "$expected" | cmp - "$tmp/out"
}

check 'less:1:' "$tmp/one file.gz"
PAGER='less -s' check 'less:unset:-s' "$tmp/one file.gz"
ln -s less "$tmp/more"
check 'more:unset:' <"$tmp/one file.gz"
export PAGER='less -s' pager_status=23
check 'less:unset:-s' "$tmp/one file.gz"
