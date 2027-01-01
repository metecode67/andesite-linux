name=netbase
version=6.6
release=1
summary="Network service, protocol, RPC and Ethernet name tables"
url="https://tracker.debian.org/pkg/netbase"
license="GPL-2.0-only"
sources=(
	"https://deb.debian.org/debian/pool/main/n/netbase/netbase_$version.tar.xz"
	"netbase-GPL-2.0.txt::https://www.gnu.org/licenses/old-licenses/gpl-2.0.txt"
)
sha256=(
	"31f7e8a37f3f07010e484f74bcbee503923b38d1a36c6a11326b804acc07224e"
	"edaef632cbb643e4e7a221717a6c441a4c1a7c918e6e4d56debc3d8739b233f6"
)
conffiles=(/etc/services /etc/protocols /etc/rpc /etc/ethertypes)

package() {
	install -Dm 644 -t "$PKG/etc" etc/{services,protocols,rpc,ethertypes}
	install -Dm 644 debian/copyright "$PKG/usr/share/licenses/netbase/copyright"
	install -Dm 644 "$SRC/netbase-GPL-2.0.txt" "$PKG/usr/share/licenses/netbase/GPL-2.0"
}
