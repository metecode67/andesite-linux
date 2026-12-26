post_install() { /usr/lib/andesite/kernel-hook; }
post_upgrade() { /usr/lib/andesite/kernel-hook; }
post_remove() { if [ -x /usr/lib/andesite/kernel-hook ]; then /usr/lib/andesite/kernel-hook; fi; }
