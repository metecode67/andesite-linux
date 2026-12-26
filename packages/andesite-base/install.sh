post_install() {
	for f in .bashrc .bash_profile; do
		[ -e /root/$f ] || cp /etc/skel/$f /root/$f
	done
	install -d /var/log /var/empty
	[ -e /var/log/wtmp ] || { : >/var/log/wtmp; chmod 664 /var/log/wtmp; chgrp utmp /var/log/wtmp; }
}
