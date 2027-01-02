name=alsa-utils
version=1.2.16
release=3
summary="ALSA mixer, player and sound card tools"
url="https://www.alsa-project.org/"
license="GPL-2.0-or-later"
sources=("https://www.alsa-project.org/files/pub/utils/alsa-utils-$version.tar.bz2" alsa.service alsa.sh)
sha256=("092399d5e8749a1d5e188e393157521cec4b75693b60ebb79bbce728cff2232c")
depends=(alsa-lib ncurses andesite-init procps-ng)

build() {
	./configure --prefix=/usr --sbindir=/usr/bin --sysconfdir=/etc --localstatedir=/var \
		--disable-alsaconf --disable-bat --disable-xmlto --disable-rst2man --disable-nls \
		--with-udev-rules-dir=/usr/lib/udev/rules.d --with-systemdsystemunitdir=no \
		--with-curses=ncursesw
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	# The dinit service restores the mixer at boot and saves it at shutdown.
	rm -f "$PKG/usr/lib/udev/rules.d/90-alsa-restore.rules"
	install -Dm644 "$RECIPE/alsa.service" "$PKG/usr/lib/dinit.d/alsa"
	install -Dm755 "$RECIPE/alsa.sh" "$PKG/usr/lib/dinit.d/scripts/alsa"
}
