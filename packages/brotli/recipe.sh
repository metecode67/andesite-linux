name=brotli
version=1.2.1
release=2
summary="Brotli compression"
url="https://github.com/google/brotli"
license="MIT"
sources=("brotli-$version.tar.gz::https://github.com/google/brotli/archive/refs/tags/v$version.tar.gz")
sha256=("98d35d11a78dc453aebb7d10c3748f3f73ff78c8267c0dc697b8631f67bf7e8f")
depends=(musl)
makedepends=(cmake ninja)

build() {
	cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=ON -DBUILD_TESTING=OFF
	ninja -C build -j"$JOBS"
}

check() (
	PKG=$(mktemp -d)
	trap 'rm -rf -- "$PKG"' EXIT
	package
	cd "$PKG"
	export LD_LIBRARY_PATH="$PKG/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
	printf 'first stream\n' >first
	printf 'second stream\n' >second
	usr/bin/brotli -0 -o one.br first
	usr/bin/brotli -0 -o two.br second
	usr/bin/unbrotli one.br
	cmp first one
	cat one.br two.br >both.br
	usr/bin/brcat both.br >actual
	cat first second >expected
	cmp expected actual
	test ! -e both
)
package() {
	DESTDIR="$PKG" ninja -C build install
	local alias
	# The upstream CLI selects its mode from argv[0]; its manual covers all three.
	for alias in brcat unbrotli; do
		ln -s brotli "$PKG/usr/bin/$alias"
		ln -s brotli.1 "$PKG/usr/share/man/man1/$alias.1"
	done
}
