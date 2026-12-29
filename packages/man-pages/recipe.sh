name=man-pages
version=6.21
release=2
summary="Manual pages of the Linux kernel and C library interfaces"
url="https://www.kernel.org/doc/man-pages/"
license="GPL-2.0-or-later"
sources=("https://cdn.kernel.org/pub/linux/docs/man-pages/man-pages-$version.tar.xz")
sha256=("074b40760c7cf9ad5c8c26e92616435d433870a5d78cbaf6269aeea11b833aa6")

package() {
	install -d "$PKG/usr/share/man"
	cp -r man/man[1-9]* "$PKG/usr/share/man/"
	cd "$PKG/usr/share/man"
	# glibc's programs, or documented better by the packages that ship them.
	rm -f man1/{getent,iconv,ldd,locale,localedef,memusage,memusagestat,mtrace,pldd,sprof}.1 \
		man5/{passwd,nscd.conf}.5 man7/man.7 man8/{ld.so,ldconfig,iconvconfig,nscd,sln,tzselect,zdump,zic}.8
}
