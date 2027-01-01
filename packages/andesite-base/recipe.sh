name=andesite-base
version=$DISTRO_VERSION
release=14
summary="Directory tree, accounts and default configuration of Andesite"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
# install.sh and the installed service and sysuser scripts need these tools.
depends=(bash coreutils sed grep gawk dinit)
conffiles=(
	/etc/passwd /etc/group /etc/shadow /etc/gshadow /etc/fstab /etc/hostname /etc/hosts
	/etc/shells /etc/profile /etc/locale.conf /etc/vconsole.conf
	/etc/issue /etc/motd /etc/skel/.bashrc /etc/skel/.bash_profile
)

package() {
	local f=$RECIPE/files d
	# Top-level directories and the merged /usr.
	install -d "$PKG"/{boot,dev,etc,home,mnt,media,opt,proc,run,srv,sys,usr,var}
	install -d "$PKG"/usr/{bin,include,lib,share/man,src,local/{bin,include,lib,share,src}}
	install -d "$PKG"/var/{cache,empty,lib,log,spool}
	install -d -m 0750 "$PKG"/root
	install -d -m 1777 "$PKG"/tmp "$PKG"/var/tmp
	ln -s usr/bin "$PKG/bin"
	ln -s usr/bin "$PKG/sbin"
	ln -s usr/lib "$PKG/lib"
	ln -s usr/lib "$PKG/lib64"
	ln -s bin "$PKG/usr/sbin"
	ln -s lib "$PKG/usr/lib64"
	ln -s ../run "$PKG/var/run"
	ln -s ../run/lock "$PKG/var/lock"
	ln -s ../proc/self/mounts "$PKG/etc/mtab"

	# Identity.
	cat >"$PKG/usr/lib/os-release" <<-EOF
		NAME="$DISTRO_NAME"
		PRETTY_NAME="$DISTRO_NAME $DISTRO_VERSION ($DISTRO_CODENAME)"
		ID=$DISTRO_ID
		VERSION="$DISTRO_VERSION ($DISTRO_CODENAME)"
		VERSION_ID=$DISTRO_VERSION
		VERSION_CODENAME=$(echo "$DISTRO_CODENAME" | tr A-Z a-z)
		ANSI_COLOR="1;36"
		HOME_URL="$url"
		BUG_REPORT_URL="$url/issues"
		LOGO=$DISTRO_ID
	EOF
	ln -s ../usr/lib/os-release "$PKG/etc/os-release"
	for d in issue motd; do
		sed "s/@NAME@/$DISTRO_NAME/;s/@VERSION@/$DISTRO_VERSION/;s/@CODENAME@/$DISTRO_CODENAME/" \
			"$f/$d" >"$PKG/etc/$d"
	done

	# Accounts and configuration.
	install -m 644 -t "$PKG/etc" "$f"/{passwd,group,fstab,hostname,hosts,shells,profile,locale.conf,vconsole.conf}
	install -m 600 -t "$PKG/etc" "$f"/{shadow,gshadow}
	install -d "$PKG"/etc/{profile.d,sysctl.d,modprobe.d,modules-load.d,tmpfiles.d}
	install -d "$PKG"/etc/dinit.d/{boot,login,network}.d
	install -Dm 644 "$f/skel.bashrc" "$PKG/etc/skel/.bashrc"
	install -Dm 644 "$f/skel.bash_profile" "$PKG/etc/skel/.bash_profile"
	install -Dm 644 "$f/sysctl-hardening.conf" "$PKG/usr/lib/sysctl.d/50-andesite.conf"
	install -Dm 644 "$f/modprobe-blacklist.conf" "$PKG/usr/lib/modprobe.d/50-andesite.conf"

	install -Dm 755 "$f/sysuser" "$PKG/usr/lib/andesite/sysuser"
	install -Dm 644 "$f/keyboards" "$PKG/usr/share/andesite/keyboards"
	install -Dm 755 "$f/service" "$PKG/usr/bin/service"
}
