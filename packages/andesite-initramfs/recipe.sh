name=andesite-initramfs
version=$DISTRO_VERSION
release=12
summary="Generator for the initial RAM file system"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(andesite-base bash busybox-static kmod cpio zstd xz coreutils findutils grep sed util-linux)
conffiles=(/etc/mkinitramfs.conf)

package() {
	install -Dm 755 "$RECIPE/mkinitramfs" "$PKG/usr/bin/mkinitramfs"
	install -Dm 644 "$RECIPE/mkinitramfs.conf" "$PKG/etc/mkinitramfs.conf"
	install -Dm 755 "$RECIPE/init" "$PKG/usr/lib/andesite/initramfs/init"
	install -Dm 755 "$RECIPE/kernel-hook" "$PKG/usr/lib/andesite/kernel-hook"
}
