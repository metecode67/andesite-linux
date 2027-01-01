name=dbus
version=1.16.6
release=4
summary="Message bus for desktop and system services"
url="https://www.freedesktop.org/wiki/Software/dbus/"
license="AFL-2.1 OR GPL-2.0-or-later"
sources=("https://dbus.freedesktop.org/releases/dbus/dbus-$version.tar.xz")
sha256=("b22886548ec21a2a8347b47f32f0b97ec911c4cac86c421dc1e9ac52ed4d354a")
depends=(musl expat andesite-base bash coreutils grep sed)
conffiles=(/etc/dbus-1/session.conf /etc/dbus-1/system.conf)
makedepends=(meson ninja pkgconf)

build() {
	meson setup build --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=lib \
		--sbindir=bin --libexecdir=lib/dbus-1.0 --buildtype=plain --wrap-mode=nodownload \
		-Druntime_dir=/run -Dsystem_pid_file=/run/dbus/pid -Dsystem_socket=/run/dbus/system_bus_socket \
		-Dsession_socket_dir=/tmp -Ddbus_user=messagebus -Dsystemd=disabled -Dselinux=disabled \
		-Dapparmor=disabled -Dlibaudit=disabled -Dx11_autolaunch=disabled -Dmodular_tests=disabled \
		-Ddoxygen_docs=disabled -Dducktype_docs=disabled -Dxml_docs=disabled -Dqt_help=disabled
	ninja -C build -j"$JOBS"
}

package() {
	DESTDIR="$PKG" ninja -C build install
	# Run-time directories come from tmpfiles.d.
	find "$PKG/run" "$PKG/var/run" -delete 2>/dev/null || :
	install -Dm 644 "$RECIPE/dbus" "$PKG/usr/lib/dinit.d/dbus"
	install -Dm 644 "$RECIPE/dbus-machine-id" "$PKG/usr/lib/dinit.d/dbus-machine-id"
	install -Dm 644 "$RECIPE/dbus.tmpfiles" "$PKG/usr/lib/tmpfiles.d/dbus.conf"
}
