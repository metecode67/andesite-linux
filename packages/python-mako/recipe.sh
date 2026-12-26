name=python-mako
version=1.4.3
release=1
summary="Template library for Python"
url="https://www.makotemplates.org/"
license="MIT"
sources=("python-mako-$version.tar.gz::https://github.com/sqlalchemy/mako/archive/refs/tags/rel_${version//./_}.tar.gz")
sha256=("233bb6599ff404f4fab751433f6c192a301b9fb1ecdc3403f6bcd81f2fde48b4")
depends=(python python-markupsafe)
makedepends=(python-setuptools)

package() {
	pip3 install --no-build-isolation --no-deps --no-index --root-user-action=ignore \
		--no-cache-dir --root "$PKG" --prefix /usr .
	find "$PKG" -name direct_url.json -delete
}
