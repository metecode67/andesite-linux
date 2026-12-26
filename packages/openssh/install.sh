# The server is not enabled by default: service enable sshd
post_install() { /usr/lib/andesite/sysuser sshd 74 /var/empty "SSH privilege separation"; }
post_upgrade() { post_install; }
