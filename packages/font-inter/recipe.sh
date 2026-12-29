name=font-inter
version=4.1
release=1
summary="Inter, a sans serif typeface for screens"
url="https://rsms.me/inter/"
license="OFL-1.1"
sources=("inter-$version.tar.gz::https://github.com/rsms/inter/archive/refs/tags/v$version.tar.gz")
sha256=("29eecf215cdc21a446718939b7729bb8c2012f19014013e21cb378903335183f")
makedepends=(woff2)

# Upstream's archive has the italic only as a web font.
build() { woff2_decompress docs/font-files/InterVariable-Italic.woff2; }

package() { install -Dm644 -t "$PKG/usr/share/fonts/inter" docs/font-files/InterVariable{,-Italic}.ttf; }
