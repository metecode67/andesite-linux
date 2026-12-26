# Start the desktop on tty1 when the administrator (or the live image) asked for it.
if [ -e /etc/andesite/desktop-autostart ] && [ -z "${WAYLAND_DISPLAY-}" ] && [ -t 0 ] &&
	[ "$(tty)" = /dev/tty1 ] && [ "$(id -u)" != 0 ] && [ -x /usr/bin/start-desktop ]; then
	# After a clean exit log out; after an error stay in the shell so that it can be read.
	start-desktop && exit
fi
