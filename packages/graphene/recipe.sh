name=graphene
version=1.10.8
release=1
summary="Small geometry library for graphics"
url="https://ebassi.github.io/graphene/"
license="MIT"
sources=("https://download.gnome.org/sources/graphene/${version%.*}/graphene-$version.tar.xz")
sha256=("a37bb0e78a419dcbeaa9c7027bcff52f5ec2367c25ec859da31dfde2928f279a")
depends=(glib)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dintrospection=disabled -Dtests=false -Dinstalled_tests=false -Dgtk_doc=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
