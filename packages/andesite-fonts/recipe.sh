name=andesite-fonts
version=$DISTRO_VERSION
release=2
summary="Default fonts and their fontconfig preferences"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(fontconfig font-inter font-jetbrains-mono font-symbols font-noto-emoji font-wqy-microhei)

package() {
	local rule
	mkdir -p "$PKG/etc/fonts/conf.d"
	for rule in 47-andesite-spacing.conf 50-andesite.conf; do
		install -Dm644 "$RECIPE/$rule" "$PKG/usr/share/fontconfig/conf.avail/$rule"
		ln -s "/usr/share/fontconfig/conf.avail/$rule" "$PKG/etc/fonts/conf.d/$rule"
	done
}
