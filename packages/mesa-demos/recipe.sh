name=mesa-demos
version=9.0.0
release=1
summary="eglinfo, es2gears and other small programs that show whether 3D graphics work"
url="https://www.mesa3d.org/"
license="MIT"
sources=("https://archive.mesa3d.org/demos/mesa-demos-$version.tar.xz")
sha256=("3046a3d26a7b051af7ebdd257a5f23bfeb160cad6ed952329cdff1e9f1ed496b")
depends=(mesa wayland libxkbcommon libdecor)
makedepends=(meson wayland-protocols)

prepare() {
	# We have no libGL, which exists for X11 alone: build only what works without it.
	sed -i "s/^dep_gl = dependency('gl')/dep_gl = dependency('gl', required : false, disabler : true)/" meson.build
	grep -q "'gl', required" meson.build
	# These two want GLU, and only programs left out use them.
	sed -i "/'readtex.c'/d; /'showbuffer.c'/d" src/util/meson.build
	# A seat may never have had a keyboard.
	sed -i 's/^\( *\)wl_keyboard_destroy(d->seat.keyboard);/\1if (d->seat.keyboard) wl_keyboard_destroy(d->seat.keyboard);/' src/egl/eglut/eglut_wayland.c
}

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload \
		-Degl=enabled -Dgles1=disabled -Dgles2=enabled -Dwayland=enabled -Dx11=disabled -Dglut=disabled -Dosmesa=disabled -Dvulkan=disabled -Dlibdrm=enabled
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
