name=venus-protocol
version=1.1.3
release=1
summary="Protocol headers for Vulkan in virtual machines, to build Mesa"
url="https://gitlab.freedesktop.org/virgl/venus-protocol"
license="MIT"
sources=("https://gitlab.freedesktop.org/virgl/venus-protocol/-/archive/v$version/venus-protocol-v$version.tar.gz")
sha256=("content:7b5f3ce3573dfafac4befe3ca57e7f0e285bea0d529375920bfe7792e1330b21")
depends=()
makedepends=(meson python-mako)

build() {
	meson setup build --prefix=/usr --libdir=lib --buildtype=plain --wrap-mode=nodownload -Dwerror=false
	ninja -C build -j"$JOBS"
}

package() { DESTDIR="$PKG" meson install -C build --no-rebuild; }
