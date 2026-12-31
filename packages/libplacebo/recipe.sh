name=libplacebo
version=7.387.0
release=2
summary="Video rendering primitives"
url="https://github.com/haasn/libplacebo"
license="LGPL-2.1-or-later"
sources=(
	"libplacebo-$version.tar.gz::https://github.com/haasn/libplacebo/archive/refs/tags/v$version.tar.gz"
	"glad-73db193f853e2ee079bf3ca8a64aa2eaf6459043.tar.gz::https://github.com/Dav1dde/glad/archive/73db193f853e2ee079bf3ca8a64aa2eaf6459043.tar.gz"
)
sha256=(
	"f9e62d3774a9c4cfd198ec3abaa88294aaade2e31c04d5ab02bcf4abc98b1df5"
	"33dbeae44d8315ece57e14eba4b1b4a02ac5406d1c4f49cd20048c91522a6b9a"
)
depends=(gcc-libs)
makedepends=(vulkan-headers meson python-jinja)

prepare() {
	# The GitHub archive has no submodule files; meson needs this one for its OpenGL backend.
	mkdir -p 3rdparty/glad
	ln -s ../../../glad-73db193f853e2ee079bf3ca8a64aa2eaf6459043/glad 3rdparty/glad/glad
}

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dvulkan=disabled -Dopengl=enabled -Dd3d11=disabled -Dglslang=disabled -Dshaderc=disabled -Dlcms=disabled -Ddovi=disabled -Dlibdovi=disabled -Dunwind=disabled -Dxxhash=disabled -Dtests=false -Ddemos=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
