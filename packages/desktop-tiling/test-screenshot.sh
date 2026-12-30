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
printf '%s\n' '[{"id":1,"name":"DP-1","rect":{},"focused":true}]' >"$tmp/bin/swaymsg.json"
stub swaymsg 'cat "$0.json"'
stub slurp '[ "${CANCEL:-0}" = 0 ] && echo "0,0 100x100"'
stub desktop-focused 'cat >/dev/null; echo "0,0 100x100"'
stub grim 'case "$FRAME" in
	screen|partial) [ "$#" = 3 ] && [ "$1" = -o ] && [ "$2" = DP-1 ] || exit 2 ;;
	region|window)  [ "$#" = 3 ] && [ "$1" = -g ] && [ "$2" = "0,0 100x100" ] || exit 2 ;;
esac
printf "%s\n" "$FRAME" >"$3"
exit "${GRIM_STATUS:-0}"'
stub wl-copy 'cat >/dev/null'
stub notify-send 'exit 0'

check_captures() {
	set -- "$XDG_PICTURES_DIR"/*.png
	if [ "$#" -ne 3 ] || [ "$(LC_ALL=C sort "$@")" != "$(printf '%s\n' region screen window)" ]; then
		echo "expected three distinct, intact screenshots from the same second" >&2
		exit 1
	fi
}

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
