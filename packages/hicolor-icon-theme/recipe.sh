name=hicolor-icon-theme
version=0.18
release=1
summary="Fallback icon theme directories"
url="https://www.freedesktop.org/wiki/Software/icon-theme/"
license="GPL-2.0-only"
sources=("https://icon-theme.freedesktop.org/releases/hicolor-icon-theme-$version.tar.xz")
sha256=("db0e50a80aa3bf64bb45cbca5cf9f75efd9348cf2ac690b907435238c3cf81d7")
makedepends=(meson)

build() { meson setup build --prefix=/usr; }

package() { DESTDIR="$PKG" meson install -C build; }
