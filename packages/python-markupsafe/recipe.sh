name=python-markupsafe
version=3.0.4
release=1
summary="HTML-safe strings for Python"
url="https://github.com/pallets/markupsafe"
license="BSD-3-Clause"
sources=("markupsafe-$version.tar.gz::https://github.com/pallets/markupsafe/archive/refs/tags/$version.tar.gz")
sha256=("d10493b310df657ec6e719f2c3e49a2e9189bfe065e3ba4b9c339c586979d5bc")
depends=(python)
makedepends=(python-setuptools)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
