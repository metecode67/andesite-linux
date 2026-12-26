name=intel-ucode
version=20261110
release=1
summary="Microcode updates for Intel processors, loaded early in the boot"
url="https://github.com/intel/Intel-Linux-Processor-Microcode-Data-Files"
license="custom: Intel Microcode License"
sources=("intel-ucode-$version.tar.gz::https://github.com/intel/Intel-Linux-Processor-Microcode-Data-Files/archive/refs/tags/microcode-$version.tar.gz")
sha256=("989a5cd345808babee491da69ed80ae5741697bc87743a71d0ba611f3fd6afa5")
depends=()
options=(nostrip)

# mkinitramfs puts these files in front of the initramfs, where the kernel
# finds them before it does anything else.
package() {
	install -d "$PKG/usr/lib/firmware/intel-ucode"
	install -m 644 -t "$PKG/usr/lib/firmware/intel-ucode" intel-ucode/*
	install -Dm 644 license "$PKG/usr/share/licenses/intel-ucode/license"
}
