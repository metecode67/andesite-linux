name=wlroots
version=0.20.3
release=3
summary="Modular Wayland compositor library"
url="https://gitlab.freedesktop.org/wlroots/wlroots"
license="MIT"
sources=("https://gitlab.freedesktop.org/wlroots/wlroots/-/releases/$version/downloads/wlroots-$version.tar.gz")
sha256=("461111b1642392c274d09b661147ed53e71e557c096ff63c9ff1ee1831b9fb62")
depends=(wayland libdrm mesa pixman libxkbcommon libinput seatd eudev libdisplay-info libxcb xcb-util-wm)
makedepends=(meson wayland-protocols hwdata xorgproto)

build() {
	# Xwayland itself is not here: it comes with the first program from Debian that may need it,
	# and is started when such a program opens a window. This says where it will be.
	mkdir -p pc
	cat > pc/xwayland.pc <<-'EOF'
		xwayland=/usr/bin/Xwayland
		have_listenfd=true
		have_terminate_delay=true
		have_no_touch_pointer_emulation=true
		have_force_xrandr_emulation=true

		Name: Xwayland
		Description: X server for programs that do not speak Wayland
		Version: 24.1.0
	EOF
	export PKG_CONFIG_PATH="$PWD/pc"
	# Without a graphics card that can do OpenGL ES 2, wlroots draws with pixman, on the processor.
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dexamples=false -Dxwayland=enabled -Dxcb-errors=disabled -Drenderers=gles2 -Dallocators=gbm,udmabuf -Dcolor-management=disabled -Dlibliftoff=disabled -Dwerror=false -Dbackends=drm,libinput
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	install -Dm 644 pc/xwayland.pc "$PKG/usr/lib/pkgconfig/xwayland.pc" # labwc asks for it too
}
