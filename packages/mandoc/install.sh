post_install() {
	makewhatis -T utf8 /usr/share/man 2>/dev/null || true
}
post_upgrade() { post_install; }
post_remove() { rm -f /usr/share/man/mandoc.db; }
