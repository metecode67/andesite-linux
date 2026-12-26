name=swaylock
version=1.8.6
release=1
summary="Screen locker for Wayland"
url="https://github.com/swaywm/swaylock"
license="MIT"
sources=("swaylock-$version.tar.gz::https://github.com/swaywm/swaylock/archive/refs/tags/v$version.tar.gz")
sha256=("904376fd012bfff888d042606539c677d90e11f8beeeccc50a9fe387fc41a686")
depends=(wayland libxkbcommon cairo)
makedepends=(meson wayland-protocols scdoc)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dpam=disabled -Dgdk-pixbuf=disabled -Dman-pages=enabled -Dzsh-completions=false -Dfish-completions=false -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# Without PAM swaylock reads /etc/shadow itself, then drops its privileges.
	chmod 4755 "$PKG/usr/bin/swaylock"
}
