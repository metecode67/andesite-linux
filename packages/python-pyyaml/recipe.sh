name=python-pyyaml
version=6.0.5
release=1
summary="YAML parser for Python"
url="https://pyyaml.org/"
license="MIT"
sources=("pyyaml-$version.tar.gz::https://github.com/yaml/pyyaml/archive/refs/tags/$version.tar.gz")
sha256=("d065fae6760e6c1207d266b1ae5fc7928d0ccdea567e4d0950386a9fb92c85e3")
depends=(python)
makedepends=(python-setuptools)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
