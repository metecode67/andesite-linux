name=base
version=1.0
release=2
summary="Everything a comfortable text-mode system needs, except kernel and boot loader"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=()
depends=(
	# file system tree, C library, service manager, package manager
	andesite-base andesite-init musl gcc-libs quarry
	# shell and core utilities
	bash bash-completion coreutils findutils grep sed gawk diffutils patch file less tree which
	tar gzip bzip2 xz zstd ncurses
	# system administration
	util-linux procps-ng psmisc shadow doas sysklogd kbd tzdata e2fsprogs dosfstools htop
	# network
	ca-certificates openssl curl netbase iproute2 iputils dhcpcd openssh chrony
	# documentation, editor, identity
	mandoc nano andesite-fetch
)
