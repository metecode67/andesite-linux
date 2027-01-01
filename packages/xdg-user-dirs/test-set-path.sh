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
