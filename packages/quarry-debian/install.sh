post_install() {
	/usr/lib/andesite/sysuser quarry-debian 380 /var/cache/quarry-debian "Makes packages from Debian's"
}
post_upgrade() {
	post_install
}
post_remove() {
	rm -rf /var/lib/quarry-debian /var/cache/quarry-debian
}
