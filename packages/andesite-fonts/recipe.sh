name=andesite-fonts
version=$DISTRO_VERSION
release=1
summary="Default fonts and their fontconfig preferences"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(fontconfig font-inter font-jetbrains-mono font-symbols font-noto-emoji font-wqy-microhei)

package() {
	install -Dm644 "$RECIPE/50-andesite.conf" "$PKG/usr/share/fontconfig/conf.avail/50-andesite.conf"
	mkdir -p "$PKG/etc/fonts/conf.d"
	ln -s /usr/share/fontconfig/conf.avail/50-andesite.conf "$PKG/etc/fonts/conf.d/50-andesite.conf"
}
