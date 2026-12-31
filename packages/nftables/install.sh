post_install() { service enable nftables; }
post_upgrade() { service enable nftables; }
