name=intel-vaapi-driver
version=2.4.1
release=2
summary="Video decoding on older Intel graphics, from 2010 to 2014 (VA-API)"
url="https://github.com/intel/intel-vaapi-driver"
license="MIT"
sources=("$name-$version.tar.gz::https://github.com/intel/intel-vaapi-driver/archive/refs/tags/$version.tar.gz")
sha256=("03cd7e16acc94f828b6e7f3087863d8ca06e99ffa3385588005b1984bdd56157")
# libva asks intel-media-driver first and this one next: that one does not know graphics older than Broadwell.
# The name of the function that libva looks for has the version of libva in it.
depends=("libva>=2.24.1" libdrm)
makedepends=(meson)

build() {
	# Its last release is from 2020, before C23. With its Wayland part it does not start where the compositor
	# has no wl_drm. Programs take the pictures as DMA-BUFs and do not need that part.
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dc_std=gnu11 -Dwith_x11=no -Dwith_wayland=no -Ddriverdir=/usr/lib/dri
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm644 COPYING "$PKG/usr/share/licenses/$name/COPYING"
}
