name=ninja
version=1.13.2
release=2
summary="Small build system with a focus on speed"
url="https://ninja-build.org/"
license="Apache-2.0"
sources=("ninja-$version.tar.gz::https://github.com/ninja-build/ninja/archive/refs/tags/v$version.tar.gz")
sha256=("974d6b2f4eeefa25625d34da3cb36bdcebe7fbce40f4c16ac0835fd1c0cbae17")
depends=(gcc-libs bash)
makedepends=(python)

build() {
	python3 configure.py --bootstrap --verbose
}

package() {
	install -Dm755 ninja "$PKG/usr/bin/ninja"
	install -Dm644 misc/bash-completion "$PKG/usr/share/bash-completion/completions/ninja"
}
