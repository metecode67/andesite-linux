post_install() {
	/usr/lib/andesite/sysuser chrony 123 /var/lib/chrony "NTP daemon"
	chown chrony:chrony /var/lib/chrony
	service enable chronyd
}
post_upgrade() {
	/usr/lib/andesite/sysuser chrony 123 /var/lib/chrony "NTP daemon"
	chown chrony:chrony /var/lib/chrony
}
