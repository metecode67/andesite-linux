name=alsa-lib
version=1.2.16.1
release=2
summary="ALSA user-space library"
url="https://www.alsa-project.org/"
license="LGPL-2.1-or-later AND BSD-3-Clause"
sources=("https://www.alsa-project.org/files/pub/lib/alsa-lib-$version.tar.bz2"
	"https://www.alsa-project.org/files/pub/lib/alsa-ucm-conf-1.2.16.1.tar.bz2")
sha256=("f740db7f488255944ffd4428416ee3390a96742856916433df468c281436480e"
        "cf3d1c07e089a83c4ece2c20f05dd6a8aab7fcd108768c38811386880575492b")
depends=(musl)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --sysconfdir=/etc --localstatedir=/var \
		--disable-static --disable-python --without-debug --without-versioned
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	cp -r "$SRC"/alsa-ucm-conf-*/ucm2 "$PKG/usr/share/alsa/"
	install -Dm644 COPYING "$PKG/usr/share/licenses/alsa-lib/COPYING"
	install -Dm644 "$SRC"/alsa-ucm-conf-*/LICENSE "$PKG/usr/share/licenses/alsa-lib/LICENSE.alsa-ucm-conf"
}
