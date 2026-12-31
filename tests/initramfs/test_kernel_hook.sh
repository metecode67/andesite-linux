#!/bin/sh
# A kernel upgrade that cannot finish, for example because /boot is full, must
# leave the old kernel to start from. Runs below a temporary root with stand-ins.
set -eu
TOP=$(cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
mkdir -p "$TMP/bin" "$TMP/boot/grub" "$TMP/etc" "$TMP/usr/bin"
below_tmp() { # script
	sed "s#/boot#$TMP/boot#g;s#/usr/lib/#$TMP/usr/lib/#g;s#/etc/#$TMP/etc/#g;s#/usr/bin/#$TMP/usr/bin/#g;s#R$TMP/#R/#g" \
		"$TOP/packages/andesite-initramfs/$1" >"$TMP/bin/$1"
}
below_tmp kernel-hook
stub() { printf '#!/bin/sh\n%s\n' "$2" >"$TMP/bin/$1"; chmod 755 "$TMP/bin/$1"; }
stub sync "echo sync \"\$(ls '$TMP/boot' | tr '\\n' ' ')\" >>'$TMP/log'"
# Like the real one, an entry for each kernel.
stub grub-mkconfig "cd '$TMP/boot' && ls vmlinuz-* >\"\$2\""
PATH=$TMP/bin:$PATH

kernel() { # version: what the package installs in place of the last one
	rm -rf "$TMP/usr/lib/modules"
	mkdir -p "$TMP/usr/lib/modules/$1/kernel"
	echo "kernel $1" >"$TMP/usr/lib/modules/$1/vmlinuz"
}
is() { # files in /boot
	have=$(cd "$TMP/boot" && echo *)
	[ "$have" = "$*" ] || { echo "/boot holds: $have"; echo "instead of:  $*"; exit 1; }
}

stub mkinitramfs "echo new >'$TMP/boot/initramfs-'\"\$2.img\""
: >"$TMP/boot/grub/grub.cfg"
kernel 1; sh "$TMP/bin/kernel-hook"
is grub initramfs-1.img vmlinuz-1
kernel 2; sh "$TMP/bin/kernel-hook"
is grub initramfs-2.img vmlinuz-2
[ "$(cat "$TMP/boot/grub/grub.cfg")" = vmlinuz-2 ]
# The new files are on the disk before the old ones go.
grep -qx 'sync grub initramfs-1.img initramfs-2.img vmlinuz-1 vmlinuz-2 ' "$TMP/log"

# No room for the initramfs, then none for the kernel either.
stub mkinitramfs 'exit 1'
kernel 3
if sh "$TMP/bin/kernel-hook" 2>"$TMP/err"; then echo "a failure went unnoticed"; exit 1; fi
grep -q 'old one stay' "$TMP/err"
is grub initramfs-2.img vmlinuz-2
[ "$(cat "$TMP/boot/grub/grub.cfg")" = vmlinuz-2 ]
stub cp "echo part >\"\$2\"; exit 1"
if sh "$TMP/bin/kernel-hook" 2>/dev/null; then echo "a failure went unnoticed"; exit 1; fi
is grub initramfs-2.img vmlinuz-2
rm "$TMP/bin/cp"

# mkinitramfs itself: a part of an archive does not stay to fill the disk.
below_tmp mkinitramfs
: >"$TMP/usr/lib/modules/3/modules.dep"
mkdir -p "$TMP/usr/lib/andesite/initramfs"
: >"$TMP/usr/lib/andesite/initramfs/init"
cp "$TMP/bin/sync" "$TMP/usr/bin/busybox"
stub modprobe :
stub depmod :
stub cpio 'cat >/dev/null; echo archive'
stub zstd cat
sh "$TMP/bin/mkinitramfs" -k 3 >/dev/null
is grub initramfs-2.img initramfs-3.img vmlinuz-2
stub cat "case \$* in *main.zst) echo part; exit 1 ;; esac; exec $(command -v cat) \"\$@\""
if sh "$TMP/bin/mkinitramfs" -k 3 2>/dev/null; then echo "a failure went unnoticed"; exit 1; fi
is grub initramfs-2.img initramfs-3.img vmlinuz-2
echo "kernel hook: ok"
