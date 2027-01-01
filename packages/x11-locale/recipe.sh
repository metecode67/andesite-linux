name=x11-locale
version=1.8.13
release=2
summary="Compose tables: dead keys and the Compose key for programs that use libxkbcommon"
url="https://www.x.org/"
license="MIT"
sources=("https://www.x.org/releases/individual/lib/libX11-$version.tar.xz")
sha256=("69606f485c2c07c14ef64f75b7bb326d48587af33795d9ab3e607c0b5f94f11c")
depends=()

# Only the data of libX11, and of it only what is for UTF-8. As in nls/Makefile.am.
pre() { cpp -undef -traditional "$1" | sed -E '/^# +[0-9]+ .*$/d; /^XCOMM/!b; s/^XCOMM$/#/; s/^XCOMM([^A-Za-z0-9_])/#\1/'; }

build() {
	cd nls
	local f
	# Upstream's cpp rules substitute X11_LOCALEDATADIR. Compose's %S
	# expands to the actual system data directory, even under XLOCALEDIR.
	for f in *.UTF-8/Compose.pre; do
		pre "$f" | sed 's|X11_LOCALEDATADIR/|%S/|g' > "${f%.pre}"
	done
	for f in compose.dir locale.alias; do
		pre "$f.pre" > "$f.1"
		sed -e '/^[^#][^	 ]*:/s/://' -e '/^[^#].*[	 ].*:/d' "$f.1" > "$f.2"
		cat "$f.2" "$f.1" > "$f"
	done
	# Do not name tables that are not there.
	sed -i -E '/^[^#]/{/UTF-8\/Compose/!d}' compose.dir
}

package() {
	cd nls
	local f
	for f in *.UTF-8/Compose compose.dir locale.alias; do install -Dm644 "$f" "$PKG/usr/share/X11/locale/$f"; done
}
