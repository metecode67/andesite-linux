name=meson
version=1.13.1
release=1
summary="High-level build system"
url="https://mesonbuild.com/"
license="Apache-2.0"
sources=("meson-$version.tar.gz::https://github.com/mesonbuild/meson/archive/refs/tags/$version.tar.gz")
sha256=("2802b90493d30db0b390894c691694ef630e7aa7e7d2a0783cf361f080fc74bd")
depends=(python ninja pkgconf)
makedepends=(python-setuptools)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
