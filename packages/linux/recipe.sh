name=linux
version=6.18.71
release=1
summary="Linux kernel (long-term support) and its modules"
url="https://www.kernel.org/"
license="GPL-2.0-only WITH Linux-syscall-note"
sources=("https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$version.tar.xz")
sha256=("d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536")
depends=(andesite-initramfs kmod)
makedepends=(bc flex bison perl elfutils openssl zstd xz kmod)
subpackages=(linux-devel)
summary_linux_devel="Files to build kernel modules outside the kernel tree"
depends_linux_devel=(elfutils openssl)
options=(nostrip)

# The kernel sets its own flags.
env_kernel() {
	unset CFLAGS CXXFLAGS LDFLAGS
	export KBUILD_BUILD_USER=build KBUILD_BUILD_HOST=andesite \
		KBUILD_BUILD_TIMESTAMP="$(date -u -d "@$SOURCE_DATE_EPOCH")"
}

prepare() {
	env_kernel
	make mrproper
	sh "$RECIPE/mkconfig" "$RECIPE"
}

build() {
	env_kernel
	make bzImage modules
}

package() {
	env_kernel
	local kver mod
	kver=$(make -s kernelrelease)
	mod=$PKG/usr/lib/modules/$kver
	make INSTALL_MOD_PATH="$PKG/usr" INSTALL_MOD_STRIP=1 DEPMOD=/bin/true modules_install
	rm -f "${mod:?}/build" "${mod:?}/source"
	install -Dm 644 arch/x86/boot/bzImage "$mod/vmlinuz"
	install -Dm 644 .config "$mod/config"
	install -Dm 644 System.map "$mod/System.map"
	depmod -b "$PKG" -F System.map "$kver"

	# What an external module needs to build.
	local dev=$mod/build d
	mkdir -p "$dev"
	install -m 644 -t "$dev" Makefile Kconfig .config Module.symvers System.map
	install -Dm 644 -t "$dev/kernel" kernel/Makefile
	install -Dm 644 -t "$dev/arch/x86" arch/x86/Makefile arch/x86/Makefile_32.cpu
	cp -a include scripts "$dev/"
	cp -a arch/x86/include "$dev/arch/x86/"
	install -Dm 755 tools/objtool/objtool "$dev/tools/objtool/objtool"
	find . -name 'Kconfig*' -not -path './tools/*' -exec install -Dm 644 {} "$dev/{}" \;
	find "$dev/scripts" "$dev/include" -name '*.o' -delete -o -name '.*.cmd' -delete
	strip --strip-debug "$dev/tools/objtool/objtool"
}

package_linux_devel() {
	local kver
	kver=$(ls "$PKG/usr/lib/modules")
	install -d "$SUBPKG/usr/lib/modules/$kver"
	mv "$PKG/usr/lib/modules/$kver/build" "$SUBPKG/usr/lib/modules/$kver/build"
}
