# shellcheck shell=bash
# For trial.sh and survey.sh: an unpacked Andesite in $root, without booting it.

inside() { # USER COMMAND...
	local id=0 home=/root user=$1
	shift
	[ "$user" = root ] || { id=1000 home=/home/$user; }
	unshare -m --propagation private bash -c '
		root=$1 id=$2 home=$3; shift 3
		mount --rbind "$root" "$root"
		mount -t proc proc "$root/proc"; mount --rbind /dev "$root/dev"; mount --rbind /sys "$root/sys"; mount -t tmpfs tmpfs "$root/run"
		mkdir -p "$root/run/user/1000" "$root/run/old"; chown 1000:1000 "$root/run/user/1000"; chmod 700 "$root/run/user/1000"
		cd "$root"; pivot_root . run/old; umount -l /run/old
		exec /usr/bin/chroot --userspec="$id:$id" / /usr/bin/env -i HOME="$home" PATH=/usr/bin XDG_RUNTIME_DIR=/run/user/1000 TERM=dumb \
			/usr/bin/bash -c "cd; $*"' _ "$root" "$id" "$home" "$@"
}

prepare() { # a user, the network, and /srv/repo as the repository
	mkdir -p "$root"/{proc,dev,sys,run,tmp}
	chmod 1777 "$root/tmp"
	cp -L /etc/resolv.conf "$root/etc/resolv.conf"
	printf 'url = file:///srv/repo\nsignature = optional\n' > "$root/etc/quarry.d/andesite.repo"
	echo "LANG=${1:-C.UTF-8}" > "$root/etc/locale.conf"
	grep -q ^test: "$root/etc/passwd" || { echo 'test:x:1000:1000::/home/test:/usr/bin/bash' >> "$root/etc/passwd"; echo 'test:x:1000:' >> "$root/etc/group"; }
	install -d -o 1000 -g 1000 "$root/home/test"
}
