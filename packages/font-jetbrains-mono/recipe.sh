name=font-jetbrains-mono
version=2.304
release=1
summary="JetBrains Mono, a monospace typeface"
url="https://www.jetbrains.com/lp/mono/"
license="OFL-1.1"
sources=("jetbrains-mono-$version.tar.gz::https://github.com/JetBrains/JetBrainsMono/archive/refs/tags/v$version.tar.gz")
sha256=("d8dab5ff24fc9e345d6c7987f2746cf8df4f870561ea89c14630b8d1729fd727")

package() { install -Dm644 -t "$PKG/usr/share/fonts/jetbrains-mono" fonts/ttf/JetBrainsMono-{Regular,Italic,Bold,BoldItalic}.ttf; }
