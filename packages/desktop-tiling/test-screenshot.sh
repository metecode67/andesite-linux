#!/bin/sh
# Regression test for desktop-screenshot. No Wayland session or real captures.
set -eu
shot=$(dirname "$0")/bin/desktop-screenshot
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/bin"
XDG_PICTURES_DIR="$tmp/Pictures with spaces"
real_date=$(command -v date)
export XDG_PICTURES_DIR real_date
PATH="$tmp/bin:$PATH"

stub() { printf '%s\n' '#!/bin/sh' "$2" >"$tmp/bin/$1"; chmod +x "$tmp/bin/$1"; }
stub date 'exec "$real_date" -u -d @0 "$@"'
# Same shape and key order as sway's get_outputs and get_tree replies, with
# the fields that matter for the focused output separated by other fields.
outputs='[{"id":1,"type":"output","focused":false,"rect":{"x":0,"y":0,"width":1920,"height":1080},"name":"HDMI-A-1","modes":[{"width":1920,"height":1080,"refresh":60000}],"features":{"adaptive_sync":false}},
{"id":2,"type":"output","focused":true,"rect":{"x":0,"y":0,"width":1280,"height":800},"name":"DP-1","modes":[],"current_workspace":"1","features":{"adaptive_sync":false}}]'
tree='{"id":1,"type":"root","focused":false,"rect":{"x":0,"y":0,"width":1280,"height":800},"nodes":[{"id":2,"type":"output","focused":false,"rect":{"x":0,"y":0,"width":1280,"height":800},"nodes":[{"id":3,"type":"workspace","focused":false,"rect":{"x":0,"y":0,"width":1280,"height":800},"nodes":[{"id":4,"type":"con","focused":true,"rect":{"x":10,"y":20,"width":300,"height":200}}],"floating_nodes":[]}],"floating_nodes":[]}],"floating_nodes":[]}'
printf '%s\n' "$outputs" >"$tmp/bin/swaymsg.outputs"
printf '%s\n' "$tree" >"$tmp/bin/swaymsg.tree"
stub swaymsg 'case "$*" in *get_outputs*) cat "$0.outputs" ;; *get_tree*) cat "$0.tree" ;; *) exit 2 ;; esac'
stub slurp '[ "${CANCEL:-0}" = 0 ] && echo "0,0 100x100"'
stub desktop-focused 'case "${1-}" in output) echo DP-1 ;; *) cat >/dev/null; echo "0,0 100x100" ;; esac'
stub grim 'case "$FRAME" in
	screen|partial) [ "$#" = 3 ] && [ "$1" = -o ] && [ "$2" = DP-1 ] || exit 2 ;;
	region|window)  [ "$#" = 3 ] && [ "$1" = -g ] && [ "$2" = "0,0 100x100" ] || exit 2 ;;
esac
printf "%s\n" "$FRAME" >"$3"
exit "${GRIM_STATUS:-0}"'
stub wl-copy 'cat >/dev/null'
stub notify-send 'exit 0'

check_captures() {
	dir=$XDG_PICTURES_DIR/Screenshots
	set -- "$dir"/*.png
	if [ "$#" -ne 3 ] || [ "$(LC_ALL=C sort "$@")" != "$(printf '%s\n' region screen window)" ]; then
		echo "expected three distinct, intact screenshots in $dir from the same second" >&2
		exit 1
	fi
	for f in "$XDG_PICTURES_DIR"/*.png; do
		[ ! -e "$f" ] || { echo "screenshot saved outside Screenshots: $f" >&2; exit 1; }
	done
}

if [ -n "${FOCUSED-}" ]; then
	[ "$(printf '%s\n' "$outputs" | "$FOCUSED" output)" = DP-1 ]
	[ "$(printf '%s\n' "$tree" | "$FOCUSED")" = "10,20 300x200" ]
fi

for mode in screen region window; do
	FRAME=$mode sh "$shot" "$mode"
done
check_captures

# Neither dismissing the region picker nor a partial failed write adds a file.
CANCEL=1 sh "$shot" region
if FRAME=partial GRIM_STATUS=1 sh "$shot" screen; then
	echo "a failed capture reported success" >&2
	exit 1
fi
check_captures
