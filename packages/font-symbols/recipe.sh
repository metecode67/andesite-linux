name=font-symbols
version=3.5.1
release=1
summary="Icon glyphs for bars and terminals (Nerd Fonts)"
url="https://www.nerdfonts.com/"
license="MIT"
_raw=https://raw.githubusercontent.com/ryanoasis/nerd-fonts/v$version
sources=("symbols-nerd-font-$version.ttf::$_raw/patched-fonts/NerdFontsSymbolsOnly/SymbolsNerdFont-Regular.ttf"
	"nerd-fonts-LICENSE-$version::$_raw/LICENSE")
sha256=("2839f0a572d4559f3f17a6fb74b8772e183f0c0a47150998ab194932cad55829"
        "1f6ad4edae6479aaace3112ede5279a23284ae54b2a34db66357aef5f64df160")

package() {
	install -Dm644 "$SRC/symbols-nerd-font-$version.ttf" "$PKG/usr/share/fonts/symbols/SymbolsNerdFont-Regular.ttf"
	install -Dm644 "$SRC/nerd-fonts-LICENSE-$version" "$PKG/usr/share/licenses/$name/LICENSE"
}
