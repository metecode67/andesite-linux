name=notify-send
version=$DISTRO_VERSION
release=2
summary="Send desktop notifications from the command line"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(basu)

build() { gcc $CFLAGS -Wall -Wextra $LDFLAGS -o "$SRC/notify-send" "$RECIPE/notify.c" -lbasu; }

check() { sh "$RECIPE/test-options.sh" "$SRC/notify-send"; }

package() { install -Dm755 "$SRC/notify-send" "$PKG/usr/bin/notify-send"; }
