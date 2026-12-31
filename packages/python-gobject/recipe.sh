name=python-gobject
version=3.58.2
release=1
summary="GLib, GTK and other GObject libraries for Python"
url="https://pygobject.gnome.org/"
license="LGPL-2.1-or-later"
sources=("https://files.pythonhosted.org/packages/source/p/pygobject/pygobject-$version.tar.gz")
sha256=("8247a76cf09b259e604d2d57320aecd5f4e904c20ce85604030f8678e3ea49e9")
depends=(python python-cairo glib cairo libffi gobject-typelibs)
makedepends=(meson gobject-introspection)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dtests=false -Dpycairo=enabled
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
