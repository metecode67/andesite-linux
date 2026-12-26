name=font-noto-emoji
version=2.051
release=1
summary="Noto colour emoji"
url="https://github.com/googlefonts/noto-emoji"
license="OFL-1.1"
_raw=https://raw.githubusercontent.com/googlefonts/noto-emoji/v$version
sources=("NotoColorEmoji-$version.ttf::$_raw/fonts/NotoColorEmoji.ttf" "noto-emoji-LICENSE-$version::$_raw/fonts/LICENSE")
sha256=("72a635cb3d2f3524c51620cdde406b217204e8a6a06c6a096ff8ed4b5fd6e27b"
        "6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2")

package() {
	install -Dm644 "$SRC/NotoColorEmoji-$version.ttf" "$PKG/usr/share/fonts/noto-emoji/NotoColorEmoji.ttf"
	install -Dm644 "$SRC/noto-emoji-LICENSE-$version" "$PKG/usr/share/licenses/$name/LICENSE"
}
