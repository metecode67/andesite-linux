name=font-wqy-microhei
version=0.2.0
release=1
summary="Compact Chinese, Japanese and Korean fallback font"
url="http://wenq.org/"
license="Apache-2.0 OR GPL-3.0-only WITH Font-exception-2.0"
sources=("https://downloads.sourceforge.net/wqy/wqy-microhei-$version-beta.tar.gz")
sha256=("2802ac8023aa36a66ea6e7445854e3a078d377ffff42169341bd237871f7213e")

package() { install -Dm644 wqy-microhei.ttc "$PKG/usr/share/fonts/wqy-microhei/wqy-microhei.ttc"; }
