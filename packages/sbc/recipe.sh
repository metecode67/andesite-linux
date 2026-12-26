name=sbc
version=2.2
release=1
summary="SBC audio codec, for Bluetooth"
url="https://www.bluez.org/"
license="LGPL-2.1-or-later"
sources=("https://cdn.kernel.org/pub/linux/bluetooth/sbc-$version.tar.xz")
sha256=("a1ada76ef35e5af9c2fbd063754dc9e37a8d989417c6eb1ecebb089b1383ae9e")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --disable-static --disable-tester --disable-tools
	make -j"$JOBS"
}

package() { make DESTDIR="$PKG" install; }
