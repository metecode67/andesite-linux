name=base-devel
version=1.0
release=1
summary="Toolchain and tools assumed present when a package is built"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=()
depends=(
	musl linux-headers binutils gcc gcc-libs make pkgconf
	bash coreutils findutils grep sed gawk diffutils patch file
	tar gzip bzip2 xz zstd cpio
	m4 bison flex perl autoconf automake libtool gettext
)
