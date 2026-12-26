name=lua5.2
version=5.2.4
release=1
summary="Lua 5.2 as a static library, for programs that need the old version"
url="https://www.lua.org/"
license="MIT"
sources=("https://www.lua.org/ftp/lua-$version.tar.gz")
sha256=("b9e2e4aad6789b3b63a056d442f7b39f0ecfca3ae0f1fc0ae4e9614401b69f4b")

build() { make -C src liblua.a CC=gcc MYCFLAGS="$CFLAGS -fPIC -DLUA_USE_LINUX"; }

package() {
	install -Dm644 src/liblua.a "$PKG/usr/lib/lua5.2/liblua.a"
	install -Dm644 -t "$PKG/usr/include/lua5.2" src/{lua,luaconf,lualib,lauxlib}.h src/lua.hpp
	mkdir -p "$PKG/usr/lib/pkgconfig"
	cat > "$PKG/usr/lib/pkgconfig/lua5.2.pc" <<-EOF
	Name: Lua
	Description: Embeddable scripting language, version 5.2
	Version: $version
	Libs: -L/usr/lib/lua5.2 -llua -lm
	Cflags: -I/usr/include/lua5.2
	EOF
}
