name=speech-dispatcher
version=0.12.1
release=1
summary="Speaks for programs, one voice at a time"
url="https://freebsoft.org/speechd"
license="GPL-2.0-or-later AND LGPL-2.1-or-later"
sources=("https://github.com/brailcom/speechd/releases/download/$version/speech-dispatcher-$version.tar.gz")
sha256=("b14a5238d287d2dcce4dd42bbd66ca65fa228e7e683708267f7b34036f7ba4b4")
depends=(musl glib dotconf libsndfile espeak-ng pipewire)
makedepends=(pkgconf python gettext)
conffiles=(/etc/speech-dispatcher/clients/emacs.conf /etc/speech-dispatcher/modules/espeak-ng.conf
	/etc/speech-dispatcher/speechd.conf)

build() {
	# libspeechd starts the server for the first program that speaks.
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --libexecdir=/usr/lib \
		--disable-static --disable-ltdl --disable-nls --with-espeak-ng --with-pipewire --with-default-audio-method=pipewire \
		--without-alsa --without-pulse --without-libao --without-oss --without-nas --without-espeak --without-flite \
		--without-pico --without-ibmtts --without-voxin --without-ivona --without-baratinoo --without-kali \
		--with-systemdsystemunitdir=no --with-systemduserunitdir=no
	make -j"$JOBS"
}

package() {
	make DESTDIR="$PKG" install
	# Of the modules, only espeak-ng has its synthesizer here. The dummy says that no other works.
	cd "$PKG/usr/lib/speech-dispatcher-modules"
	find . -type f ! -name sd_espeak-ng ! -name sd_dummy ! -name sd_generic -delete
	find "$PKG/etc/speech-dispatcher/modules" "$PKG/usr/share/speech-dispatcher/conf/modules" -type f ! -name espeak-ng.conf -delete
	# The assistant for the configuration file needs one more Python module.
	rm -rf "$PKG/usr/bin/spd-conf" "$PKG"/usr/lib/python3*/site-packages/speechd_config
}
