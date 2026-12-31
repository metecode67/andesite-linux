post_install() { service enable nftables; }
post_upgrade() {
	# Release 1 had no boot default. After migration, keep the administrator's choice.
	if [ "$1" = 1.1.7-1 ]; then post_install; fi
}
