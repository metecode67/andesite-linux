name=busybox-static
version=1.38.0
release=3
summary="Static busybox for the initramfs and rescue"
url="https://busybox.net/"
license="GPL-2.0-only"
sources=("https://busybox.net/downloads/busybox-$version.tar.bz2")
sha256=("34f9ea6ff8636f2c9241153b9114eefa9e65674a45318ae1ef95bb5f31c53bb2")
depends=()
makedepends=(musl linux-headers perl)

# *.patch are the security fixes missing from the 1.38.0 tarball, taken from
# Alpine's busybox package (aports main/busybox).

set_opt() { sed -i "/^\(# \)\?CONFIG_$1[ =]/d" .config; echo "$2" >>.config; }
build() {
	local o
	make defconfig
	set_opt STATIC 'CONFIG_STATIC=y'
	set_opt PIE '# CONFIG_PIE is not set'
	# tc needs kernel interfaces that were removed in 6.8
	set_opt TC '# CONFIG_TC is not set'
	set_opt FEATURE_TC_INGRESS '# CONFIG_FEATURE_TC_INGRESS is not set'
	# musl has no utmp database
	set_opt FEATURE_UTMP '# CONFIG_FEATURE_UTMP is not set'
	set_opt FEATURE_WTMP '# CONFIG_FEATURE_WTMP is not set'
	set_opt FEATURE_PREFER_APPLETS '# CONFIG_FEATURE_PREFER_APPLETS is not set'
	# The small modprobe of the default configuration takes only one module and no
	# -a, with which the initramfs loads the drivers of all devices.
	set_opt MODPROBE_SMALL '# CONFIG_MODPROBE_SMALL is not set'
	for o in MODPROBE INSMOD RMMOD LSMOD MODINFO DEPMOD FEATURE_MODPROBE_BLACKLIST \
		FEATURE_LSMOD_PRETTY_2_6_OUTPUT FEATURE_MODUTILS_ALIAS FEATURE_MODUTILS_SYMBOLS; do
		set_opt $o "CONFIG_$o=y"
	done
	set_opt EXTRA_CFLAGS "CONFIG_EXTRA_CFLAGS=\"$CFLAGS\""
	yes '' | make oldconfig >/dev/null || true
	make
	./busybox --list | wc -l
	grep -q '^CONFIG_MODPROBE=y' .config
}
package() { install -Dm755 busybox "$PKG/usr/bin/busybox"; }
