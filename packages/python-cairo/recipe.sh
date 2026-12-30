name=python-cairo
version=1.29.2
release=1
summary="Python bindings of the cairo drawing library"
url="https://pycairo.readthedocs.io/"
license="LGPL-2.1-only OR MPL-1.1"
sources=("https://files.pythonhosted.org/packages/source/p/pycairo/pycairo-$version.tar.gz")
sha256=("3e69fff74fe64f5ba2dfa31f67c6bdf26413342574047437d2ac520d35e9a489")
depends=(python cairo)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dtests=false -Dno-x11=true
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
