name=git
version=2.98.0
release=3
summary="Distributed version control system"
url="https://git-scm.com/"
license="GPL-2.0-only"
sources=("https://cdn.kernel.org/pub/software/scm/git/git-$version.tar.xz"
	"https://cdn.kernel.org/pub/software/scm/git/git-manpages-$version.tar.xz")
sha256=("e47d8a27b093a7f1c3bb7dd0b11af9a9f187b14b62349033f45e7e3c7ad15725"
        "36be2202577841bf61fbf5c7fe52bc82e9ad0656df4d01633353396c0df2b39d")
depends=(musl bash coreutils grep sed curl openssl expat zlib pcre2 perl less nano)
makedepends=(gettext)

_make() {
	make prefix=/usr sysconfdir=/etc perllibdir=/usr/share/perl5/vendor_perl \
		CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" USE_LIBPCRE2=1 NO_REGEX=NeedsStartEnd NO_RUST=1 NO_TCLTK=1 NO_PYTHON=1 \
		ICONV_OMITS_BOM=Yes INSTALL_SYMLINKS=1 NO_INSTALL_HARDLINKS=1 \
		DEFAULT_PAGER=less DEFAULT_EDITOR=nano "$@"
}

build() {
	_make all
	_make -C contrib/diff-highlight
}

# Verify the actual compiled defaults even on a build host with both helpers
# already installed. A standalone Git installation must bring them along.
check() (
	unset GIT_EDITOR GIT_PAGER VISUAL EDITOR PAGER
	export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null TERM=xterm
	local role helper
	for role in GIT_PAGER GIT_EDITOR; do
		helper=$(./git var "$role") || return 1
		if [[ " ${depends[*]} " != *" $helper "* ]] || ! command -v "$helper" >/dev/null; then
			echo "Git's $role ($helper) is not an installed runtime dependency" >&2
			return 1
		fi
	done
)

package() {
	_make DESTDIR="$PKG" install
	mkdir -p "$PKG/usr/share/man"
	cp -r "$SRC"/man[1-9]* "$PKG/usr/share/man/"
	install -Dm 644 contrib/completion/git-completion.bash "$PKG/usr/share/bash-completion/completions/git"
	install -Dm 644 contrib/completion/git-prompt.sh "$PKG/usr/share/git/git-prompt.sh"
	install -Dm 755 contrib/diff-highlight/diff-highlight "$PKG/usr/share/git/diff-highlight"
}
