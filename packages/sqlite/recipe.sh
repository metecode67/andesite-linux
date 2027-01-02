name=sqlite
version=3.55.0
release=2
summary="Self-contained SQL database engine"
url="https://www.sqlite.org/"
license="blessing"
sources=("https://www.sqlite.org/2026/sqlite-autoconf-3550000.tar.gz")
sha256=("1d9c4569215c99f8e8e1c4a8aa405a89105de45bb1ce010a6bfba9dfa74049e8")
depends=(musl readline zlib)

build() {
	export CPPFLAGS="-DSQLITE_ENABLE_COLUMN_METADATA=1 -DSQLITE_ENABLE_UNLOCK_NOTIFY=1 \
		-DSQLITE_ENABLE_DBSTAT_VTAB=1 -DSQLITE_SECURE_DELETE=1 -DSQLITE_ENABLE_STMTVTAB=1 \
		-DSQLITE_MAX_VARIABLE_NUMBER=250000"
	./configure --prefix=/usr --libdir=/usr/lib --mandir=/usr/share/man \
		--disable-static --fts4 --fts5 --rtree --soname=legacy
	make
}
package() { make DESTDIR="$PKG" install; }
