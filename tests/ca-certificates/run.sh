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
# Generate a throwaway public certificate; the test never stores a private key.
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc \
	-config /dev/null -subj /CN=Andesite-bundle-test -days 1 \
	-keyout /dev/null -out /tmp/public.pem 2>/dev/null
openssl x509 -in /tmp/public.pem -addreject serverAuth -trustout -out /tmp/limited.pem
# A local chain can be embedded in an annotated, owner-only PEM export.
# The key-shaped block below is only a non-secret marker.
{
	echo 'An administrator-only note'
	sed -e '/^-----/s/$/  /' -e 's/$/\r/' /tmp/public.pem
	printf '%s\n' '-----BEGIN PRIVATE KEY-----' 'not-a-key' '-----END PRIVATE KEY-----'
	cat /tmp/limited.pem
	cat /tmp/public.pem
} >"$local_ca"
chmod 0600 "$local_ca"
# An incomplete second object must not install the first one from the same
# malformed file. An unrelated file with no certificate is ignored as before.
{ cat /tmp/public.pem; echo '-----BEGIN CERTIFICATE-----'; echo incomplete; } >/etc/ca-certificates/bad.crt
echo 'no PEM here' >/etc/ca-certificates/empty.crt
# OpenSSL's -trustout writes only a TRUSTED CERTIFICATE block; it is still a
# valid local trust anchor without an ordinary CERTIFICATE beside it.
cp /tmp/limited.pem /etc/ca-certificates/trusted-only.crt
refresh() { sh /tmp/updater; }
check_bundle() {
	{ printf '%s\n\n' "$1"; cat /tmp/public.pem /tmp/limited.pem /tmp/public.pem; printf '\n'; cat /tmp/limited.pem; } >/tmp/expected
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
