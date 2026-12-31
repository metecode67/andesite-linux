#!/bin/sh
# Exercise the setter and its normal lookup client without touching a login.
set -eu
bin=${1:?expected xdg-user-dirs binary directory}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
HOME=$tmp/ann
XDG_CONFIG_HOME=$tmp/config
XDG_CONFIG_DIRS=$tmp/defaults
export HOME XDG_CONFIG_HOME XDG_CONFIG_DIRS
mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_CONFIG_DIRS"

set_folder() { "$bin/xdg-user-dirs-update" --set DOWNLOAD "$1"; }
expect_line() { grep -Fqx "XDG_DOWNLOAD_DIR=\"$1\"" "$XDG_CONFIG_HOME/user-dirs.dirs"; }
expect_folder() {
    got=$("$bin/xdg-user-dir" DOWNLOAD)
    [ "$got" = "$1" ] || { printf 'expected <%s>, got <%s>\n' "$1" "$got" >&2; exit 1; }
}

# Similar account names or an external backup path are not inside HOME.
sibling="$tmp/ann-backup/Incoming files"
set_folder "$sibling"
expect_folder "$sibling"
expect_line "$sibling"

set_folder "$HOME/Incoming files"
expect_folder "$HOME/Incoming files"
expect_line '$HOME/Incoming files'

# Choosing HOME itself disables a special folder; preserve that convention.
set_folder "$HOME"
expect_line '$HOME/'

# A trailing slash already marks a component boundary.
HOME=$HOME/
set_folder "${HOME}Archive"
expect_line '$HOME/Archive'

# The updater and the lookup helper each read user-dirs.dirs. Both must
# consume a whole setting, including when the escaped value exceeds 512 bytes.
HOME=${HOME%/}
part='long directory component for the path test'
suffix=''
i=0
while [ "$i" -lt 16 ]; do
    suffix="$suffix/$part"
    i=$((i + 1))
done
suffix="$suffix/"'a "quote" and a \ backslash'
for prefix in "$HOME" "$tmp/ann-backup"; do
    long=$prefix$suffix
    mkdir -p "$long"
    set_folder "$long"
    expect_folder "$long"
    cfg=$XDG_CONFIG_HOME/user-dirs.dirs
    before=$(grep '^XDG_DOWNLOAD_DIR=' "$cfg")
    "$bin/xdg-user-dirs-update" --set MUSIC "$HOME/Music"
    [ "$(grep '^XDG_DOWNLOAD_DIR=' "$cfg")" = "$before" ]
    expect_folder "$long"
    [ "$("$bin/xdg-user-dir" MUSIC)" = "$HOME/Music" ]
done

# A real read error (opening a directory for reading) is not an empty
# first-run file. A separate output path makes unintended saves visible.
XDG_CONFIG_HOME=$tmp/unreadable-config
mkdir -p "$XDG_CONFIG_HOME/user-dirs.dirs"
output=$tmp/previous-output
printf '%s\n' 'keep previous output' > "$output"
if "$bin/xdg-user-dirs-update" --dummy-output "$output" --set MUSIC "$HOME/Music"; then
    printf '%s\n' 'unexpected successful update after input read error' >&2
    exit 1
fi
[ "$(cat "$output")" = 'keep previous output' ]
