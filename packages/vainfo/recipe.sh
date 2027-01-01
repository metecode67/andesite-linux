name=vainfo
version=2.24.0
release=2
summary="Report the installed VA-API driver and supported video acceleration capabilities"
url="https://github.com/intel/libva-utils"
license="MIT"
sources=("https://github.com/intel/libva-utils/releases/download/$version/libva-utils-$version.tar.bz2")
sha256=("7f066b33f369bdfb5d8f7644d623b4263acc230a438ee380473450d687e3faa8")
depends=(musl libva libdrm wayland)
makedepends=(pkgconf)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin \
		--enable-drm --enable-wayland --disable-x11 --disable-tests
	# Build only the capability diagnostic and its local display helper.
	make -C common -j"$JOBS"
	make -C vainfo -j"$JOBS" vainfo
}

check() {
	# This upstream help path exits before opening a display or initializing VA-API.
	local displays
	displays=$(vainfo/vainfo --display help)
	grep -qxF '  drm' <<<"$displays"
	grep -qxF '  wayland' <<<"$displays"
	# Compile the real parser and DRM display helper with inert device hooks.
	${CC:-cc} $CFLAGS -UNDEBUG -DHAVE_VA_DRM -DHAVE_VA_WAYLAND \
		$(pkg-config --cflags libva libdrm) -Icommon common/va_display.c \
		common/va_display_drm.c "$RECIPE/test-display-device.c" $LDFLAGS \
		-Wl,--wrap=open,--wrap=close -o test-display-device
	./test-display-device
}

package() {
	make -C vainfo DESTDIR="$PKG" install
	install -Dm644 COPYING "$PKG/usr/share/licenses/vainfo/COPYING"
}
