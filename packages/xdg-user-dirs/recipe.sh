name=xdg-user-dirs
version=0.20
release=2
summary="Creates and names the folders of a home directory, such as Downloads"
url="https://www.freedesktop.org/wiki/Software/xdg-user-dirs/"
license="GPL-2.0-or-later"
sources=("https://user-dirs.freedesktop.org/releases/xdg-user-dirs-$version.tar.xz")
sha256=("b8e34286278f4fef3e1bfe9685c395ccc0eb50c14d3a2fb4953dd00fbfd3af39")
depends=(musl)
makedepends=(meson ninja gettext)
conffiles=(/etc/xdg/autostart/xdg-user-dirs.desktop /etc/xdg/user-dirs.conf /etc/xdg/user-dirs.defaults)

build() {
	meson setup build --prefix=/usr --libdir=lib --sysconfdir=/etc --buildtype=plain --wrap-mode=nodownload -Ddocs=false
	ninja -C build -j"$JOBS"
}

check() { sh "$RECIPE/test-set-path.sh" build/src; }

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
