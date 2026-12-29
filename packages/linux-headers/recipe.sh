name=linux-headers
version=6.18.71
release=1
summary="Kernel headers for user space"
url="https://www.kernel.org/"
license="GPL-2.0-only WITH Linux-syscall-note"
sources=("https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$version.tar.xz")
sha256=("d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536")
depends=()

package() {
	# headers_install does the same with rsync, which is not in the build root.
	make ARCH=x86_64 headers
	find usr/include -type f ! -name '*.h' -delete
	mkdir -p "$PKG/usr"
	cp -r usr/include "$PKG/usr/"
}
