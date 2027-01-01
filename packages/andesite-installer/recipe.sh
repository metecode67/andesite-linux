name=andesite-installer
version=$DISTRO_VERSION
release=27
summary="Installs Andesite on a disk, with dialogs or from an answer file"
url="https://github.com/metecode67/andesite-linux"
license="MIT"
sources=("tree::src/installer")
depends=(bash coreutils grep sed gawk findutils "util-linux>=2.41" e2fsprogs dosfstools cryptsetup eudev kbd tzdata "quarry>=1.0-7")

package() {
	install -Dm 755 andesite-install "$PKG/usr/bin/andesite-install"
	install -Dm 644 ui.sh "$PKG/usr/share/andesite-install/ui.sh"
	install -Dm 644 -t "$PKG/usr/share/andesite-install/profiles" profiles/*
	install -Dm 644 answers.example "$PKG/usr/share/doc/andesite-install/answers.example"
}
