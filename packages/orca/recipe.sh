name=orca
version=51.0
release=1
summary="Screen reader: says and explains what is on the screen"
url="https://orca.gnome.org/"
license="LGPL-2.1-or-later"
sources=("https://download.gnome.org/sources/orca/${version%.*}/orca-$version.tar.xz")
sha256=("8bc3e44bc5b7b66ec7e0cc5c82695c0075661922745d25724f5fc84a25602108")
depends=(python python-gobject python-cairo python-dasbus at-spi2-core gtk3 speech-dispatcher procps-ng
	andesite-fonts adwaita-icon-theme)
makedepends=(meson gettext desktop-file-utils glib)

prepare() {
	# The help is for GNOME's help viewer.
	sed -i "/^subdir('help')/d" meson.build
}

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dmathcat=false -Dspiel=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# andesite-session starts it when it is wanted.
	rm -rf "$PKG/etc/xdg" "$PKG/usr/lib/systemd"
}
