name=wireplumber
version=0.5.21
release=1
summary="Session and policy manager for PipeWire"
url="https://pipewire.pages.freedesktop.org/wireplumber/"
license="MIT"
sources=("https://gitlab.freedesktop.org/pipewire/wireplumber/-/archive/$version/wireplumber-$version.tar.gz")
sha256=("163f8e49725a1d442c7223799fad4764b1e07b18fd8218d6a4f9b2ac3096f844")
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
