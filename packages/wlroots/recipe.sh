name=wlroots
version=0.20.3
release=2
summary="Modular Wayland compositor library"
url="https://gitlab.freedesktop.org/wlroots/wlroots"
license="MIT"
sources=("https://gitlab.freedesktop.org/wlroots/wlroots/-/releases/$version/downloads/wlroots-$version.tar.gz")
sha256=("461111b1642392c274d09b661147ed53e71e557c096ff63c9ff1ee1831b9fb62")
depends=(wayland libdrm mesa pixman libxkbcommon libinput seatd eudev libdisplay-info)
makedepends=(meson wayland-protocols hwdata)

build() {
	# Without a graphics card that can do OpenGL ES 2, wlroots draws with pixman, on the processor.
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dexamples=false -Dxwayland=disabled -Drenderers=gles2 -Dallocators=gbm,udmabuf -Dcolor-management=disabled -Dlibliftoff=disabled -Dwerror=false -Dbackends=drm,libinput
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
}
