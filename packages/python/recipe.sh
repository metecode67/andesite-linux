name=python
version=3.15.3
release=2
summary="Python programming language"
url="https://www.python.org/"
license="PSF-2.0"
sources=("https://www.python.org/ftp/python/$version/Python-$version.tar.xz")
sha256=("56662f9aa410e0477977b21dcda5f81884e5e0083c915e7259d2f4ccde4fb1a8")
depends=(musl zlib bzip2 xz zstd libffi openssl expat sqlite ncurses readline util-linux-libs bash coreutils which)
makedepends=(util-linux)
provides=(python3)

build() {
	./configure --prefix=/usr --libdir=/usr/lib --enable-shared \
		--enable-loadable-sqlite-extensions \
		--with-system-expat \
		--with-ensurepip=install \
		--with-readline=readline \
		--with-ssl-default-suites=openssl \
		--without-static-libpython \
		--disable-test-modules
	make -j"$JOBS"
}

check() {
	LD_LIBRARY_PATH=$PWD ./python -c 'import ssl, sqlite3, ctypes, lzma, bz2, zlib, readline, curses, uuid, hashlib, compression.zstd'
}

package() {
	make -j1 DESTDIR="$PKG" install
	ln -sf python3 "$PKG/usr/bin/python"
	ln -sf pip3 "$PKG/usr/bin/pip"
	ln -sf pydoc3 "$PKG/usr/bin/pydoc"
	# There is no Tk in the distribution, and the test suite is 30 MB.
	cd "$PKG/usr/lib/python${version%.*}"
	rm -rf ./test ./idlelib ./turtledemo ./tkinter ./turtle.py
	find "$PKG/usr/bin" -name 'idle*' -delete
	find "$PKG/usr/lib" -name '*.opt-[12].pyc' -delete
}
