name=dav1d
version=1.6.0
release=1
summary="AV1 video decoder"
url="https://code.videolan.org/videolan/dav1d"
license="BSD-2-Clause"
sources=("https://downloads.videolan.org/pub/videolan/dav1d/$version/dav1d-$version.tar.xz")
sha256=("bf6e056c1260cd0de03bacc41a49c738809750c7c3544ec2629070dc512562b7")
depends=(musl)
makedepends=(meson nasm)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Denable_tests=false -Denable_tools=false -Denable_docs=false
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
