helper() { # starts services as their own user; only the bus may run it
	chgrp messagebus /usr/lib/dbus-1.0/dbus-daemon-launch-helper
	chmod 4750 /usr/lib/dbus-1.0/dbus-daemon-launch-helper
}
post_install() {
	/usr/lib/andesite/sysuser messagebus 81 /run/dbus "D-Bus message bus"
	helper
	service enable dbus
}
post_upgrade() { helper; }
