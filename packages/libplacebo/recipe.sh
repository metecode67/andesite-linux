name=libplacebo
version=7.387.0
release=1
summary="Video rendering primitives"
url="https://github.com/haasn/libplacebo"
license="LGPL-2.1-or-later"
sources=("libplacebo-$version.tar.gz::https://github.com/haasn/libplacebo/archive/refs/tags/v$version.tar.gz")
sha256=("f9e62d3774a9c4cfd198ec3abaa88294aaade2e31c04d5ab02bcf4abc98b1df5")
depends=(gcc-libs)
makedepends=(vulkan-headers meson python-jinja)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dvulkan=disabled -Dopengl=disabled -Dd3d11=disabled -Dglslang=disabled -Dshaderc=disabled -Dlcms=disabled -Ddovi=disabled -Dlibdovi=disabled -Dunwind=disabled -Dxxhash=disabled -Dtests=false -Ddemos=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
