name=python-jinja
version=3.1.6
release=1
summary="Template engine for Python"
url="https://jinja.palletsprojects.com/"
license="BSD-3-Clause"
sources=("jinja-$version.tar.gz::https://github.com/pallets/jinja/archive/refs/tags/$version.tar.gz")
sha256=("2074b22a72caa65474902234b320d73463d6d4c223ee49f4b433495758356337")
depends=(python python-markupsafe)
makedepends=(python-flit-core)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
