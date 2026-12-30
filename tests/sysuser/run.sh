#!/bin/sh
# Test package account provisioning only against disposable account files.
set -eu
helper=$(dirname "$0")/../../packages/andesite-base/files/sysuser
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/etc" "$tmp/before"
SYSUSER_ETC=$tmp/etc
export SYSUSER_ETC
etc=$SYSUSER_ETC
run() { "${SYSUSER_TEST_SHELL:-sh}" "$helper" "$@"; }
cat >"$etc/passwd" <<'PASSWD'
root:x:0:0:root:/root:/bin/sh
svcXone:x:0042:5:Existing service:/var/lib/existing:/usr/bin/nologin
PASSWD
cat >"$etc/group" <<'GROUP'
root:x:0:
svcXone:x:5:
video:x:44:
grpXone:x:45:
grp.one:x:46:svcXone
GROUP
cat >"$etc/shadow" <<'SHADOW'
root:!:20000::::::
svcXone:!:20000::::::
SHADOW
cat >"$etc/gshadow" <<'GSHADOW'
root:!::
svcXone:!::
video:!::
grpXone:!::
grp.one:!::
GSHADOW

reject() {
	cp "$etc"/* "$tmp/before/"
	if run "$@" >"$tmp/out" 2>&1; then
		echo "sysuser accepted unsafe input: $*" >&2
		exit 1
	fi
	for file in passwd group shadow gshadow; do cmp "$etc/$file" "$tmp/before/$file"; done
}

for uid in 0 00 0042 -1 abc 4294967295 18446744073709551616; do
	reject service "$uid" /var/empty Test
	reject -g service "$uid"
done
reject 'bad:name' 50 /var/empty Test
reject -g 'bad[group' 50
reject service 50 /var/empty 'bad:comment'
reject service 50 '/var/invalid:home' Test
reject service 50 /var/empty 'bad
newline'
reject service 50 "$(printf '/var/invalid\rhome')" Test
reject service 50 /var/empty Test video missing
reject service 50 /var/empty Test 'invalid/group'

# The literal dot must not match svcXone or grpXone. The historical ID with
# leading zeros is occupied, so a request for 42 falls back to 41.
run svc.one 42 /var/empty 'literal\ntext' grp.one
grep -Fxq 'svc.one:x:41:41:literal\ntext:/var/empty:/usr/bin/nologin' "$etc/passwd"
grep -Fxq 'svc.one:x:41:' "$etc/group"
grep -Fxq 'svc.one:!:20000::::::' "$etc/shadow"
grep -Fxq 'grp.one:x:46:svcXone,svc.one' "$etc/group"
grep -Fxq 'grpXone:x:45:' "$etc/group"
cp "$etc"/* "$tmp/before/"
run svc.one 42 /var/empty 'literal\ntext' grp.one
for file in passwd group shadow gshadow; do cmp "$etc/$file" "$tmp/before/$file"; done

# The private group may be supplied as a supplementary group on first install.
run private-user 52 /var/empty 'Private' private-user
grep -Fxq 'private-user:x:52:private-user' "$etc/group"
run -g service-group 60
grep -Fxq 'service-group:x:60:' "$etc/group"
grep -Fxq 'service-group:!::' "$etc/gshadow"
run -g max-service-group 4294967294
grep -Fxq 'max-service-group:x:4294967294:' "$etc/group"
echo 'sysuser checks passed'
