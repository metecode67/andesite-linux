name=python-packaging
version=26.4
release=1
summary="Python version and requirement handling"
url="https://github.com/pypa/packaging"
license="Apache-2.0 OR BSD-2-Clause"
sources=("packaging-$version.tar.gz::https://github.com/pypa/packaging/archive/refs/tags/$version.tar.gz")
sha256=("3b2c03aa67b871127125250e0bebdfb25488cffca0bc1f3477646ff9ecf868af")
depends=(python)
makedepends=(python-flit-core)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
