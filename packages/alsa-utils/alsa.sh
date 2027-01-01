#!/bin/sh
# Restore the saved mixer levels at boot, save them at shutdown.
state=/var/lib/alsa/asound.state
grep -q '^ *[0-9]' /proc/asound/cards 2>/dev/null || exit 0
case $1 in
start)
	if [ -f "$state" ]; then
		# A restore can fail after applying some cards' saved levels.
		# Report that error; never unmute every card as if this were first boot.
		exec alsactl -f "$state" restore
	fi
	if [ -e "$state" ] || [ -L "$state" ]; then
		printf 'alsa: not a regular mixer state file: %s\n' "$state" >&2
		exit 1
	fi
	# First boot: many cards start muted.
	alsactl init >/dev/null 2>&1
	for c in $(sed -n 's/^ *\([0-9][0-9]*\) .*/\1/p' /proc/asound/cards); do
		for m in Master PCM Speaker Headphone Front; do
			amixer -q -c "$c" sset "$m" 80% unmute 2>/dev/null
		done
	done
	exit 0 ;;
stop)
	mkdir -p /var/lib/alsa && alsactl -f "$state" store ;;
esac
