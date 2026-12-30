name=python-setuptools
version=84.2.1
release=1
summary="Python build backend and packaging library"
url="https://github.com/pypa/setuptools"
license="MIT"
sources=("setuptools-$version.tar.gz::https://github.com/pypa/setuptools/archive/refs/tags/v$version.tar.gz")
sha256=("99f6fbe42e4857bf52f43915a9505e2a9d1439f9c7652823a22822fd73d35bb0")
depends=(python)
makedepends=()

# The archive describes only the commands that write its own metadata; do that first.
build() { python3 setup.py -q egg_info; }

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
