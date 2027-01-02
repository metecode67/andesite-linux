name=andesite-shell
version=$DISTRO_VERSION
release=130
summary="The Andesite desktop: shell, Settings, Files, Software and other apps"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::src/shell")
depends=(musl glib gtk4 libadwaita libpng gtk4-layer-shell gtksourceview wireplumber pipewire wayland libxcb mesa
	andesited andesite-artwork andesite-fonts adwaita-icon-theme gsettings-desktop-schemas
	webp-pixbuf-loader labwc foot dbus doas desktop-file-utils xdg-user-dirs wlr-randr wl-clipboard grim xkeyboard-config tzdata)
makedepends=(meson ninja wayland-protocols eudev xorgproto)
subpackages=(andesited andesite-greeter andesite-live)

summary_andesited="System service behind the Andesite desktop"
depends_andesited=(musl glib eudev shadow quarry dinit dbus andesite-base)
summary_andesite_greeter="Graphical login and first-start assistant"
depends_andesite_greeter=(musl glib gtk4 libadwaita labwc dbus seatd dinit andesite-splash
	andesite-artwork andesite-shell andesite-base wireplumber pipewire)
summary_andesite_live="Welcome window and graphical installer of the live system"
depends_andesite_live=(musl glib gtk4 libadwaita andesite-shell andesite-installer wireplumber pipewire)
conffiles_andesite_live=(/etc/xdg/autostart/org.andesite.Welcome.desktop)

build() {
	meson setup build --prefix=/usr --libdir=lib --libexecdir=lib/andesite --sysconfdir=/etc \
		--localstatedir=/var --buildtype=plain --wrap-mode=nodownload
	ninja -C build -j"$JOBS"
}

check() { meson test -C build --print-errorlogs; }

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }

# give <path below / of the main package>...: move files to the subpackage
give() {
	local f
	for f in "$@"; do
		mkdir -p "$SUBPKG/$(dirname "$f")"
		mv "$PKG/$f" "$SUBPKG/$f"
	done
	find "$PKG" -mindepth 1 -type d -empty -delete
}

package_andesited() {
	give usr/lib/andesite/andesited usr/lib/dinit.d/andesited \
		usr/share/dbus-1/system.d/org.andesite.System1.conf \
		usr/share/dbus-1/system-services/org.andesite.System1.service
}

package_andesite_greeter() {
	give usr/bin/andesite-greeter usr/bin/andesite-sessiond usr/bin/andesite-setup \
		usr/lib/andesite/greeter-session usr/lib/andesite/greeter-session-run \
		usr/lib/dinit.d/greeter usr/lib/tmpfiles.d/greeter.conf usr/share/andesite/greeter/labwc
}

package_andesite_live() {
	give usr/bin/andesite-installer usr/bin/andesite-welcome etc/xdg/autostart/org.andesite.Welcome.desktop \
		usr/share/applications/org.andesite.Installer.desktop usr/share/applications/org.andesite.Welcome.desktop
}
