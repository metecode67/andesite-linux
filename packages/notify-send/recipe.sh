name=notify-send
version=$DISTRO_VERSION
release=3
summary="Send desktop notifications from the command line"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
depends=(basu)

build() { gcc $CFLAGS -Wall -Wextra $LDFLAGS -o "$SRC/notify-send" "$RECIPE/notify.c" -lbasu; }

check() {
	sh "$RECIPE/test-options.sh" "$SRC/notify-send"
	gcc $CFLAGS -Wall -Wextra $LDFLAGS -o "$SRC/test-hints" "$RECIPE/test-hints.c" -lbasu
	"$SRC/test-hints"
}

package() { install -Dm755 "$SRC/notify-send" "$PKG/usr/bin/notify-send"; }
