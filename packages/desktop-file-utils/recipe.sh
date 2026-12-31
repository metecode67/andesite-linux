name=desktop-file-utils
version=0.28
release=2
summary="Tools for .desktop files"
url="https://www.freedesktop.org/wiki/Software/desktop-file-utils/"
license="GPL-2.0-or-later"
sources=("https://www.freedesktop.org/software/desktop-file-utils/releases/desktop-file-utils-$version.tar.xz")
sha256=("4401d4e231d842c2de8242395a74a395ca468cd96f5f610d822df33594898a70")
depends=(glib)
makedepends=(meson)

prepare() { patch -Np1 -i "$RECIPE/validate-before-write.patch"; }

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

check() {
	# Meson only creates the desktop-file-edit alias at install time.
	sh "$RECIPE/test-validated-write.sh" "$PWD/build/src"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 "$RECIPE/desktop-database.trigger" "$PKG/usr/lib/quarry/triggers/desktop-database"
}
