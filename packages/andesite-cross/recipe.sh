name=andesite-cross
version=1.0
release=1
summary="Optional private Debian and Ubuntu applications for Software"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::src/cross")
depends=(python python-gobject gtk3 ca-certificates squashfs-tools desktop-file-utils)

build() {
	cc $CFLAGS -fPIC -ffreestanding -fno-stack-protector -nostdlib -shared \
		-Wl,-e,_start,-z,defs,-z,noexecstack -o interpreter.so interpreter.c
	if readelf -r interpreter.so | grep -q R_X86_64; then
		echo "ELF bridge must have no dynamic relocations" >&2
		return 1
	fi
}

package() {
	install -Dm755 interpreter.so "$PKG/usr/lib/ld-linux-x86-64.so.2"
	install -Dm755 andesite-cross "$PKG/usr/bin/andesite-cross"
	install -d "$PKG/usr/lib/andesite-cross"
	install -m644 ./*.py "$PKG/usr/lib/andesite-cross/"
	install -Dm644 org.andesite.Cross.Image.desktop \
		"$PKG/usr/share/applications/org.andesite.Cross.Image.desktop"
}
