name=wireplumber
version=0.5.21
release=1
summary="Session and policy manager for PipeWire"
url="https://pipewire.pages.freedesktop.org/wireplumber/"
license="MIT"
sources=("https://gitlab.freedesktop.org/pipewire/wireplumber/-/archive/$version/wireplumber-$version.tar.gz")
sha256=("content:82e1da0a9d1b2f4878605bddc25e6fd5a6b646df25368530a8694530025b17d9")
depends=(pipewire glib lua)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Ddoc=disabled -Dsystem-lua=true -Dsystem-lua-version=5.4 -Delogind=disabled -Dsystemd=disabled -Dsystemd-user-service=false -Dtests=false -Ddbus-tests=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
