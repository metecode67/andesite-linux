#!/bin/sh
# Rejected edits must leave both source and destination launchers untouched.
set -eu
export LC_ALL=C
bin=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir bin source target empty
ln -s "$bin/desktop-file-install" bin/desktop-file-edit

reject_validation() {
	if "$@" >failure.log 2>&1; then
		echo 'invalid launcher was accepted' >&2; exit 1
	fi
	grep -F 'Failed to validate the created desktop file' failure.log >/dev/null
}

cat >snapshot <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Original launcher
Name[tr]=Başlatıcı
Exec=true
ENTRY
cp snapshot source/example.desktop
chmod 640 source/example.desktop
reject_validation bin/desktop-file-edit --remove-key=Name source/example.desktop
cmp snapshot source/example.desktop
test "$(stat -c %a source/example.desktop)" = 640

sed 's/Original launcher/Already installed/' snapshot >installed
cp installed target/example.desktop
chmod 600 target/example.desktop
for dir in target empty; do
	reject_validation "$bin/desktop-file-install" --dir="$dir" --delete-original --remove-key=Name source/example.desktop
done
cmp snapshot source/example.desktop
cmp installed target/example.desktop
test "$(stat -c %a target/example.desktop)" = 600
test ! -e empty/example.desktop

bin/desktop-file-edit --set-name='Edited launcher' source/example.desktop
"$bin/desktop-file-validate" source/example.desktop
test "$(stat -c %a source/example.desktop)" = 640
grep -Fx 'Name=Edited launcher' source/example.desktop >/dev/null
"$bin/desktop-file-install" --dir=target --mode=640 --delete-original source/example.desktop
test ! -e source/example.desktop
"$bin/desktop-file-validate" target/example.desktop
grep -Fx 'Name=Edited launcher' target/example.desktop >/dev/null
test "$(stat -c %a target/example.desktop)" = 640
