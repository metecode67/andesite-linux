name=grub
version=2.14
release=5
summary="Boot loader for BIOS and UEFI"
url="https://www.gnu.org/software/grub/"
license="GPL-3.0-or-later"
_unifont=18.0.02
sources=(
	"https://ftp.gnu.org/gnu/grub/grub-$version.tar.xz"
	"https://ftp.gnu.org/gnu/unifont/unifont-$_unifont/unifont-$_unifont.pcf.gz"
)
sha256=("bc8d3c73535b8838d8c8e2654d73edc4e6ae8c8acdb45d5df5dc9a1547446d43"
	"6e8f2a3aa591d84a2f0196e754cb9cc6e877f5bf7ef0191a1ab1c8f7ab5d9f26")
depends=(musl lvm2 xz freetype bash grep sed coreutils gawk util-linux efibootmgr)
makedepends=(bison flex pkgconf gzip font-inter python bsd-compat-headers)
conffiles=(/etc/default/grub /etc/grub.d/{00_header,10_linux,25_bli,30_uefi-firmware,40_custom,41_custom})

prepare() {
	# Menu entries say "Andesite Linux", not "Andesite Linux GNU/Linux".
	sed -i 's|OS="${GRUB_DISTRIBUTOR} GNU/Linux"|OS="${GRUB_DISTRIBUTOR}"|' util/grub.d/10_linux.in
	grep -q 'OS="${GRUB_DISTRIBUTOR}"$' util/grub.d/10_linux.in
}

build() {
	# The boot loader runs without an operating system; it sets its own flags.
	unset CFLAGS CXXFLAGS LDFLAGS
	# With --image-base, binutils 2.47 puts room for the ELF header before the
	# code, and grub-mkimage rejects the i386-pc kernel. Make configure use -Ttext.
	export ax_cv_check_ldflags___Wl___image_base_0x400000=no
	local p
	for p in i386-pc x86_64-efi; do
		mkdir -p "$SRC/$p"
		(cd "$SRC/$p" && "$OLDPWD/configure" --prefix=/usr --sbindir=/usr/bin --sysconfdir=/etc \
			--libdir=/usr/lib --target="${p%-*}" --with-platform="${p#*-}" --program-prefix= \
			--with-bootdir=/boot --with-grubdir=grub --disable-werror --disable-nls --disable-efiemu \
			--enable-device-mapper --enable-liblzma --enable-grub-mkfont --disable-grub-mount \
			TARGET_CC=gcc TARGET_OBJCOPY=objcopy TARGET_STRIP=strip TARGET_NM=nm TARGET_RANLIB=ranlib \
			&& make)
	done
}

package() {
	make -C "$SRC/i386-pc" DESTDIR="$PKG" install
	make -C "$SRC/x86_64-efi" DESTDIR="$PKG" install
	# Development files of the module interface.
	find "$PKG/usr/lib/grub" \( -name '*.module' -o -name '*.image' -o -name 'kernel.exec' -o -name 'gdb*' -o -name gmodule.pl \) -delete

	local t="$PKG/usr/share/grub/themes/andesite" size
	gzip -dc "$SRC/unifont-$_unifont.pcf.gz" >"$SRC/unifont.pcf"
	"$SRC/i386-pc/grub-mkfont" -n Unifont -o "$PKG/usr/share/grub/unicode.pf2" "$SRC/unifont.pcf"
	install -d "$t"
	install -m 644 -t "$t" "$RECIPE"/theme/*
	for size in 14 17 22; do
		"$SRC/i386-pc/grub-mkfont" -o "$t/inter-$size.pf2" -n Inter -s $size \
			-r 0x20-0x17f,0x2010-0x203a /usr/share/fonts/inter/InterVariable.ttf
	done

	install -Dm 644 "$RECIPE/default" "$PKG/etc/default/grub"
	rm -f "${PKG:?}"/etc/grub.d/{20_linux_xen,30_os-prober,README}

	# Both kinds of boot image can be made from what was installed.
	"$SRC/i386-pc/grub-mkimage" -d "$PKG/usr/lib/grub/i386-pc" -O i386-pc -p /boot/grub -o "$SRC/test.img" \
		biosdisk part_msdos ext2 normal
	"$SRC/x86_64-efi/grub-mkimage" -d "$PKG/usr/lib/grub/x86_64-efi" -O x86_64-efi -p /boot/grub -o "$SRC/test.efi" \
		part_gpt fat normal
}
