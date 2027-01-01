name=pipewire
version=1.6.12
release=3
summary="Audio and video server"
url="https://pipewire.org/"
license="MIT AND LGPL-2.1-or-later AND GPL-2.0-only"
sources=("https://gitlab.freedesktop.org/pipewire/pipewire/-/archive/$version/pipewire-$version.tar.gz")
sha256=("content:dc7488abe12fb55b36f9e9cbba482cb2b4891ee7e23f0a2bfa2f1c31e378f00e")
depends=(alsa-lib dbus eudev ncurses readline glib sbc bluez)
makedepends=(meson)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --localstatedir=/var --sbindir=bin --buildtype=plain --wrap-mode=nodownload \
		-Dauto_features=disabled -Dtests=disabled -Dexamples=disabled -Dalsa=enabled -Dbluez5=enabled -Dbluez5-backend-native-mm=disabled -Dbluez5-codec-aptx=disabled -Dpipewire-alsa=enabled -Daudioconvert=enabled -Daudiomixer=enabled -Daudiotestsrc=enabled -Dspa-plugins=enabled -Dsupport=enabled -Dcontrol=enabled -Ddbus=enabled -Dudev=enabled -Dv4l2=enabled -Dvideoconvert=enabled -Dreadline=enabled -Dflatpak=disabled -Dpw-cat=disabled -Dgsettings=disabled -Dgsettings-pulse-schema=disabled -Drlimits-install=false -Dpam-defaults-install=false -Dlegacy-rtkit=false -Dudevrulesdir=/usr/lib/udev/rules.d "-Dsession-managers=[]"
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" meson install -C build --no-rebuild
	# Programs that only know ALSA play through PipeWire too.
	mkdir -p "$PKG/etc/alsa/conf.d"
	ln -s /usr/share/alsa/alsa.conf.d/50-pipewire.conf /usr/share/alsa/alsa.conf.d/99-pipewire-default.conf "$PKG/etc/alsa/conf.d/"
}
