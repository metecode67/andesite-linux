name=python-flit-core
version=4.2.0
release=1
summary="Minimal Python build backend"
url="https://github.com/pypa/flit"
license="BSD-3-Clause"
sources=("flit-$version.tar.gz::https://github.com/pypa/flit/archive/refs/tags/$version.tar.gz")
sha256=("ba328f4e91228e499e6ddcaff98fae8e184d78db9556978b3ba83955885d643a")
depends=(python)
makedepends=()

package() {
	cd flit_core
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
