name=andesite-init
version=$DISTRO_VERSION
release=8
summary="Boot services and shutdown for Andesite"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(andesite-base bash coreutils grep sed dinit eudev kmod util-linux e2fsprogs kbd iproute2 sysklogd)

package() {
	install -Dm 644 -t "$PKG/usr/lib/dinit.d" "$RECIPE"/services/*
	install -Dm 755 -t "$PKG/usr/lib/andesite/boot" "$RECIPE"/scripts/*
	chmod 644 "$PKG/usr/lib/andesite/boot/lib"
	install -Dm 755 "$RECIPE/tmpfiles" "$PKG/usr/lib/andesite/tmpfiles"
	install -Dm 644 -t "$PKG/usr/lib/tmpfiles.d" "$RECIPE"/tmpfiles.d/*.conf
	install -Dm 755 "$RECIPE/shutdown-hook" "$PKG/usr/lib/dinit/shutdown-hook"
}
