name=font-noto-emoji
version=2026.09.24+unicode18_0
release=2
summary="Noto colour emoji"
url="https://github.com/googlefonts/noto-emoji"
license="OFL-1.1"
_raw=https://raw.githubusercontent.com/googlefonts/noto-emoji/v2026-09-24-unicode18_0
sources=("NotoColorEmoji-$version.ttf::$_raw/2D/fonts/NotoColorEmoji.ttf" "noto-emoji-LICENSE-$version::$_raw/2D/fonts/LICENSE")
sha256=("15671215ab769fdc7162a045d56fd7d7e477c51b04e6b3c761d914d8fdd6cc44"
        "6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2")

package() {
	install -Dm644 "$SRC/NotoColorEmoji-$version.ttf" "$PKG/usr/share/fonts/noto-emoji/NotoColorEmoji.ttf"
	install -Dm644 "$SRC/noto-emoji-LICENSE-$version" "$PKG/usr/share/licenses/$name/LICENSE"
}
