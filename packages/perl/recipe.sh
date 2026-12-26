name=perl
version=5.44.0
release=1
summary="Practical Extraction and Report Language"
url="https://www.perl.org/"
license="Artistic-1.0-Perl OR GPL-1.0-or-later"
sources=("https://www.cpan.org/src/5.0/perl-$version.tar.xz")
sha256=("505cf43912e9480495c344c70260452e32aa2a73c546a026b3f100053b23ce91")
depends=(musl zlib bzip2)

build() {
	export BUILD_ZLIB=False BUILD_BZIP2=False BZIP2_LIB=/usr/lib BZIP2_INCLUDE=/usr/include
	./Configure -des -Dcc=gcc -Darchname=x86_64-linux-thread-multi \
		-Dprefix=/usr -Dvendorprefix=/usr -Dsiteprefix=/usr/local \
		-Dprivlib=/usr/share/perl5/core_perl -Darchlib=/usr/lib/perl5/core_perl \
		-Dvendorlib=/usr/share/perl5/vendor_perl -Dvendorarch=/usr/lib/perl5/vendor_perl \
		-Dsitelib=/usr/local/share/perl5/site_perl -Dsitearch=/usr/local/lib/perl5/site_perl \
		-Dbin=/usr/bin -Dscriptdir=/usr/bin -Dsitebin=/usr/local/bin \
		-Dman1dir=/usr/share/man/man1 -Dman3dir=/usr/share/man/man3 -Dman1ext=1 -Dman3ext=3pm \
		-Dlibpth=/usr/lib -Dusethreads -Duseshrplib -Dcf_by=andesite -Dcf_email=root@localhost \
		-Dmyhostname=andesite -Dperladmin=root@localhost -Dcf_time="Sat Dec 26 00:00:00 UTC 2026" \
		-Doptimize="$CFLAGS" -Dldflags="$LDFLAGS" -Dlddlflags="-shared $LDFLAGS"
	make
}
check() { LC_ALL=C make test_harness; }
package() {
	make DESTDIR="$PKG" install
	find "$PKG" -name '*.0' -empty -delete
	rm -rf "$PKG/usr/local"
}
