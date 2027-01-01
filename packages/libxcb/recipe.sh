name=libxcb
version=1.17.0
release=1
summary="Library to speak the X protocol"
url="https://xcb.freedesktop.org/"
license="MIT"
sources=("https://xorg.freedesktop.org/archive/individual/lib/libxcb-$version.tar.gz")
sha256=("2c69287424c9e2128cb47ffe92171e10417041ec2963bceafb65cb3fcf8f0b85")
depends=(libxau)
makedepends=(pkgconf xcb-proto xorgproto)

build() {
	# The compositor is the only program here that speaks X11: to the windows of programs from
	# elsewhere. So only the extensions that it uses are built.
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --without-doxygen --disable-devel-docs \
		--disable-damage --disable-dbe --disable-dpms --disable-dri2 --disable-dri3 --disable-glx --disable-present --disable-randr \
		--disable-record --disable-screensaver --disable-sync --disable-xevie --disable-xfree86-dri --disable-xinerama --disable-xinput \
		--disable-xkb --disable-xprint --disable-selinux --disable-xtest --disable-xv --disable-xvmc
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	rm -r "$PKG/usr/share/man" # a page for every function
}
