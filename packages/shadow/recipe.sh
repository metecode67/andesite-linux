name=shadow
version=4.21.1
release=2
summary="Users, groups, passwords, login and su"
url="https://github.com/shadow-maint/shadow"
license="BSD-3-Clause"
sources=("https://github.com/shadow-maint/shadow/releases/download/$version/shadow-$version.tar.xz")
sha256=("152995040083fff50aab77be76e674efe1dab32958e03deb37f8cbd06efb0e5a")
depends=(musl bash)
conffiles=(/etc/limits /etc/login.access /etc/login.defs /etc/default/useradd)

build() {
	./configure --prefix=/usr --bindir=/usr/bin --sbindir=/usr/bin --libdir=/usr/lib \
		--sysconfdir=/etc --localstatedir=/var --disable-static --disable-nls \
		--without-libpam --without-selinux --without-audit --without-acl --without-attr \
		--without-libbsd --without-nscd --without-sssd \
		--with-group-name-max-length=32 --enable-subordinate-ids --disable-logind \
		--with-bcrypt
	make
}
package() {
	make DESTDIR="$PKG" ubindir=/usr/bin usbindir=/usr/bin install
	# groups is in coreutils
	rm -f "$PKG/usr/bin/groups" "$PKG"/usr/share/man/man1/groups.1
	rm -rf "$PKG"/etc/pam.d "$PKG"/usr/share/man/??  "$PKG"/usr/share/man/??_??
	sed -i -E \
		-e 's/^#?(ENCRYPT_METHOD)\s.*/\1\tSHA512/' \
		-e 's/^#?\s*(SHA_CRYPT_MIN_ROUNDS)\s.*/\1\t100000/' \
		-e 's/^#?\s*(SHA_CRYPT_MAX_ROUNDS)\s.*/\1\t100000/' \
		-e 's/^#?(CREATE_HOME)\s.*/\1\tyes/' \
		-e 's/^#?(UMASK)\s.*/\1\t\t022/' \
		-e 's/^#?(HOME_MODE)\s.*/\1\t0700/' \
		-e 's,^(ENV_SUPATH)\s.*,\1\tPATH=/usr/local/bin:/usr/bin,' \
		-e 's,^(ENV_PATH)\s.*,\1\tPATH=/usr/local/bin:/usr/bin,' \
		-e 's,^(MAIL_CHECK_ENAB)\s.*,\1\tno,' \
		"$PKG/etc/login.defs"
	mkdir -p "$PKG/etc/default"
	cat >"$PKG/etc/default/useradd" <<-EOF
	# Defaults of useradd(8)
	HOME=/home
	SHELL=/bin/bash
	SKEL=/etc/skel
	CREATE_MAIL_SPOOL=no
	EOF
}
