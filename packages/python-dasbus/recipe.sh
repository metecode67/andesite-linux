name=python-dasbus
version=1.7
release=1
summary="D-Bus library for Python"
url="https://dasbus.readthedocs.io/"
license="LGPL-2.1-or-later"
sources=("https://files.pythonhosted.org/packages/source/d/dasbus/dasbus-$version.tar.gz")
sha256=("a8850d841adfe8ee5f7bb9f82cf449ab9b4950dc0633897071718e0d0036b6f6")
depends=(python python-gobject)
makedepends=(python-setuptools)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
