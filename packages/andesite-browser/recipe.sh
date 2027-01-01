name=andesite-browser
version=$DISTRO_VERSION
release=115
summary="Web Browser, on WebKit"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::src/shell")
provides=(web-browser)
depends=(glib gtk4 libadwaita webkitgtk sqlite wireplumber pipewire andesite-shell)
makedepends=(meson ninja)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dparts=browser -Ddaemon=false
	ninja -C build -j"$JOBS" browser/andesite-browser
}

package() {
	# The rest of the project is in andesite-shell.
	install -Dm755 build/browser/andesite-browser "$PKG/usr/bin/andesite-browser"
	install -Dm644 browser/org.andesite.Browser.desktop "$PKG/usr/share/applications/org.andesite.Browser.desktop"
}
