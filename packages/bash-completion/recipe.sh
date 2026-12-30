name=bash-completion
version=2.19.0
release=1
summary="Programmable completion for bash"
url="https://github.com/scop/bash-completion"
license="GPL-2.0-or-later"
sources=("https://github.com/scop/bash-completion/releases/download/$version/bash-completion-$version.tar.xz")
sha256=("2cd4103fedb5ab801d5dcee45fecc894a5452a76c9d4986039692b2f8899829f")
depends=(bash)
conffiles=(/etc/profile.d/bash_completion.sh)

build() {
	./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libdir=/usr/lib --sbindir=/usr/bin
	make
}
package() { make DESTDIR="$PKG" install; }
