post_install() { update-ca-certificates; }
post_upgrade() { update-ca-certificates; }
post_remove() { rm -f /etc/ssl/certs/ca-certificates.crt; }
