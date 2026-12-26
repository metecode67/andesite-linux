post_install() {
	/usr/lib/andesite/sysuser dhcpcd 90 /var/lib/dhcpcd "DHCP client"
	service enable dhcpcd
}
post_upgrade() { /usr/lib/andesite/sysuser dhcpcd 90 /var/lib/dhcpcd "DHCP client"; }
