#!/bin/sh
# Exercise the installed command without modifying the host trust store.
set -eu
src=$(dirname "$0")/../../packages/ca-certificates/update-ca-certificates
timeout 30s bwrap --unshare-pid --die-with-parent --ro-bind / / --dev /dev \
	--tmpfs /etc --tmpfs /usr/share --tmpfs /tmp \
	--ro-bind "$src" /tmp/updater -- /bin/sh -eu <<'TEST'
mkdir -p /etc/ca-certificates /usr/share/ca-certificates
local_ca='/etc/ca-certificates/extra anchor.crt'
vendor=/usr/share/ca-certificates/mozilla.pem
bundle=/etc/ssl/certs/ca-certificates.crt
printf '%s\n' '-----BEGIN CERTIFICATE-----' 'fixture' '-----END CERTIFICATE-----' >"$local_ca"
refresh() { sh /tmp/updater; }
check_bundle() {
	{ printf '%s\n\n# %s\n' "$1" "$local_ca"; cat "$local_ca"; echo; } >/tmp/expected
	cmp /tmp/expected "$bundle"
	[ "$(stat -c %a "$bundle")" = 644 ]
}

echo initial >"$vendor"
refresh
check_bundle initial
rm "$vendor"
if refresh 2>/tmp/missing.log; then echo 'missing vendor input should fail' >&2; exit 1; fi
check_bundle initial
[ "$(find /etc/ssl/certs -mindepth 1 | wc -l)" -eq 1 ]

# Hold one writer inside cat while a second rebuild runs to completion.
mkfifo "$vendor"
refresh &
pid=$!
exec 3>"$vendor"
rm "$vendor"
echo second >"$vendor"
refresh
check_bundle second
echo first >&3
exec 3>&-
wait "$pid"
check_bundle first
[ "$(find /etc/ssl/certs -mindepth 1 | wc -l)" -eq 1 ]
TEST
