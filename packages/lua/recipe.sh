name=lua
version=5.4.9
release=2
summary="Embeddable scripting language"
url="https://www.lua.org/"
license="MIT"
sources=("https://www.lua.org/ftp/lua-$version.tar.gz")
sha256=("2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6")
depends=(musl readline)

build() {
	make -C src -j"$JOBS" all CC=gcc MYCFLAGS="$CFLAGS -fPIC -DLUA_USE_LINUX -DLUA_USE_READLINE" \
		MYLIBS="-lreadline" MYLDFLAGS="$LDFLAGS"
	# Upstream builds only a static library.
	gcc -shared $LDFLAGS -Wl,-soname,liblua.so.5.4 -o src/liblua.so.5.4 \
		-Wl,--whole-archive src/liblua.a -Wl,--no-whole-archive -lm
	gcc $LDFLAGS -o src/lua src/lua.o -Lsrc -l:liblua.so.5.4 -lreadline
}

check() {
	LD_LIBRARY_PATH=src src/lua -E - <<-'LUA'
	assert(string.format("%d", 6 * 7) == "42")
	local abi = assert(_VERSION:match("^Lua (%d+%.%d+)$"))
	local function check(path, suffix)
	  local function position(prefix)
	    local template = prefix .. "/" .. suffix
	    return assert((";" .. path .. ";"):find(";" .. template .. ";", 1, true), template)
	  end
	  assert(position("/usr/local") < position("/usr"))
	end
	check(package.path, "share/lua/" .. abi .. "/?.lua")
	check(package.path, "share/lua/" .. abi .. "/?/init.lua")
	check(package.cpath, "lib/lua/" .. abi .. "/?.so")
	LUA
}

package() {
	make install INSTALL_TOP="$PKG/usr" INSTALL_MAN="$PKG/usr/share/man/man1" INSTALL_LMOD="$PKG/usr/share/lua/5.4" INSTALL_CMOD="$PKG/usr/lib/lua/5.4"
	install -m755 src/liblua.so.5.4 "$PKG/usr/lib/liblua.so.5.4"
	ln -s liblua.so.5.4 "$PKG/usr/lib/liblua.so"
	mkdir -p "$PKG/usr/lib/pkgconfig"
	cat > "$PKG/usr/lib/pkgconfig/lua5.4.pc" <<-EOF
	Name: Lua
	Description: Embeddable scripting language
	Version: $version
	Libs: -L/usr/lib -llua -lm
	Cflags: -I/usr/include
	EOF
	ln -s lua5.4.pc "$PKG/usr/lib/pkgconfig/lua.pc"
}
