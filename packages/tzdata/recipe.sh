name=tzdata
version=2026f
release=4
summary="Time zone data"
url="https://www.iana.org/time-zones"
# LicenseRef-TZ-Public-Domain is the declaration in the installed upstream LICENSE.
license="LicenseRef-TZ-Public-Domain AND BSD-3-Clause"
sources=(
	"https://data.iana.org/time-zones/releases/tzcode$version.tar.gz"
	"https://data.iana.org/time-zones/releases/tzdata$version.tar.gz"
)
sha256=("5a18da01393679ef2559214dc687563f7f3d05691f6f58b7fbc0166f3e796cd6"
	"01b4a91cec5167ed48c11e8ab78f2048cead78ce94b0cafcad0ae8c5a3044d3d")
depends=(musl)

# Both archives unpack without a top-level directory.
build() { cd "$SRC"; make VERSION="$version" CC=cc CFLAGS="$CFLAGS -DHAVE_GETTEXT=0" LDFLAGS="$LDFLAGS" zic zdump tzdata.zi; }

package() {
	cd "$SRC"
	local z="$PKG/usr/share/zoneinfo"
	./zic -b fat -d "$z" africa antarctica asia australasia europe northamerica southamerica etcetera backward factory
	install -m 644 -t "$z" iso3166.tab zone.tab zone1970.tab tzdata.zi leapseconds leap-seconds.list
	install -Dm 755 -t "$PKG/usr/bin" zic zdump
	install -Dm 755 tzselect.ksh "$PKG/usr/bin/tzselect"
	local notices="$PKG/usr/share/licenses/tzdata"
	install -Dm 644 LICENSE "$notices/LICENSE"
	# zdump links strftime.o. Preserve its complete upstream BSD notice.
	awk '/^\/\* Copyright / { notice = 1 }
	     notice { print; if (/\*\//) { complete = 1; exit } }
	     END { exit !complete }' strftime.c > "$notices/strftime-BSD-3-Clause"
}
