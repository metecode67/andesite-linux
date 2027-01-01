name=tzdata
version=2026f
release=6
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
depends=(musl bash coreutils gawk)

# Both archives unpack without a top-level directory.
build() {
	cd "$SRC"
	make VERSION="$version" CC=cc CFLAGS="$CFLAGS -DHAVE_GETTEXT=0" LDFLAGS="$LDFLAGS" \
		zic zdump tzselect tzdata.zi
}

package() {
	cd "$SRC"
	local z="$PKG/usr/share/zoneinfo"
	./zic -b fat -d "$z" africa antarctica asia australasia europe northamerica southamerica etcetera backward factory
	install -m 644 -t "$z" iso3166.tab zone.tab zone1970.tab zonenow.tab tzdata.zi leapseconds leap-seconds.list
	install -Dm 755 -t "$PKG/usr/bin" zic zdump tzselect
	local notices="$PKG/usr/share/licenses/tzdata"
	install -Dm 644 LICENSE "$notices/LICENSE"
	# zdump links strftime.o. Preserve its complete upstream BSD notice.
	awk '/^\/\* Copyright / { notice = 1 }
	     notice { print; if (/\*\//) { complete = 1; exit } }
	     END { exit !complete }' strftime.c > "$notices/strftime-BSD-3-Clause"
}

# Exercise the installed selector, not the build-tree .ksh template.
check() (
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	cd "$PKG"
	local selector="$PKG/usr/bin/tzselect"
	local tabledir="$PKG/usr/share/zoneinfo"
	test "$("$selector" --version)" = "tzselect (tzcode) $version" || return 1
	# Use the staged 'now' table and its compiled zone, never the host's data.
	test "$(printf '1\n1\n' | TZDIR="$tabledir" "$selector" \
		-t zonenow -c +3539+13944 -n 1)" = Asia/Tokyo
)
