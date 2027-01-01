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
stub sync "echo sync \"\$(ls '$TMP/boot' | tr '\\n' ' ')\" >>'$TMP/log'; [ ! -e '$TMP/fail-sync' ]"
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
# Do not remove the previous kernel pair or change its menu when flushing the
# new files to disk fails. A later successful run must still finish the upgrade.
cp "$TMP/boot/vmlinuz-1" "$TMP/old-kernel"
cp "$TMP/boot/initramfs-1.img" "$TMP/old-initramfs"
cp "$TMP/boot/grub/grub.cfg" "$TMP/old-menu"
kernel 2
: >"$TMP/fail-sync"
if sh "$TMP/bin/kernel-hook" 2>"$TMP/err"; then
	echo "boot filesystem sync failure went unnoticed" >&2
	exit 1
fi
cmp "$TMP/old-kernel" "$TMP/boot/vmlinuz-1"
cmp "$TMP/old-initramfs" "$TMP/boot/initramfs-1.img"
cmp "$TMP/old-menu" "$TMP/boot/grub/grub.cfg"
rm "$TMP/fail-sync"
sh "$TMP/bin/kernel-hook"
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
chmod +x "$TMP/bin/mkinitramfs"
mkdir "$TMP/work"
export TMPDIR=$TMP/work
: >"$TMP/usr/lib/modules/3/modules.dep"
mkdir -p "$TMP/usr/lib/andesite/initramfs"
: >"$TMP/usr/lib/andesite/initramfs/init"
cp "$TMP/bin/sync" "$TMP/usr/bin/busybox"
stub modprobe :
stub depmod :
stub cpio 'cat >/dev/null; echo archive'
stub zstd cat
"$TMP/bin/mkinitramfs" -k 3 >/dev/null
is grub initramfs-2.img initramfs-3.img vmlinuz-2
archive=$TMP/boot/initramfs-3.img
cp "$archive" "$TMP/complete.img"

# A memory-constrained TMPDIR may have space for the unpacked module tree,
# but not for another compressed archive. Refuse precisely that additional
# write and allow a private regular file next to the output instead.
stub zstd "dest=\$(readlink /proc/\$\$/fd/1)
case \$dest in
  '$TMP/work/'*) echo partial; exit 1 ;;
  '$TMP/boot/initramfs-3.img.new.'*) cat >/dev/null; echo archive ;;
  *) echo unexpected destination >&2; exit 1 ;;
esac"
"$TMP/bin/mkinitramfs" -k 3 >/dev/null
cmp "$TMP/complete.img" "$archive"
[ "$(stat -c %a "$archive")" = 600 ]
is grub initramfs-2.img initramfs-3.img vmlinuz-2
[ -z "$(ls -A "$TMPDIR")" ]

# Do not follow or remove an unrelated predictable .new path. Two generators
# writing the same image also need different private staging files.
printf 'untouched' >"$TMP/sentinel"
ln -s "$TMP/sentinel" "$archive.new"
"$TMP/bin/mkinitramfs" -k 3 >/dev/null
[ -L "$archive.new" ] && [ "$(cat "$TMP/sentinel")" = untouched ]
rm "$archive.new"
# The published output replaces a symlink itself, never its target.
rm "$archive"
ln -s "$TMP/sentinel" "$archive"
"$TMP/bin/mkinitramfs" -k 3 >/dev/null
[ ! -L "$archive" ] && [ "$(cat "$TMP/sentinel")" = untouched ]
cmp "$TMP/complete.img" "$archive"
stub zstd "dest=\$(readlink /proc/\$\$/fd/1); printf '%s\\n' \"\$dest\" >>'$TMP/destinations'; cat >/dev/null; sleep 0.1; echo archive"
"$TMP/bin/mkinitramfs" -k 3 >/dev/null & one=$!
"$TMP/bin/mkinitramfs" -k 3 >/dev/null & two=$!
wait "$one"
wait "$two"
[ "$(sort -u "$TMP/destinations" | wc -l)" = 2 ]
cmp "$TMP/complete.img" "$archive"
is grub initramfs-2.img initramfs-3.img vmlinuz-2
[ -z "$(ls -A "$TMPDIR")" ]
stub zstd cat

# The compressor can exit successfully after receiving an incomplete archive.
# Test the direct entry point with an existing image and successful zstd.
archive_failure() {
	if "$TMP/bin/mkinitramfs" -k 3 2>"$TMP/err"; then
		echo "$1 failure went unnoticed" >&2
		exit 1
	fi
	cmp "$TMP/complete.img" "$archive"
	is grub initramfs-2.img initramfs-3.img vmlinuz-2
	[ -z "$(ls -A "$TMPDIR")" ]
	grep -Fq "cannot create ${2:-the initramfs archive}" "$TMP/err"
}
stub cpio 'cat >/dev/null; echo partial; exit 1'
archive_failure cpio
stub cpio 'cat >/dev/null; echo archive'

real_find=$(command -v find)
stub find "if [ \"\$1\" = . ]; then echo .; exit 1; fi; exec '$real_find' \"\$@\""
archive_failure find
rm "$TMP/bin/find"
real_sort=$(command -v sort)
stub sort "case \$PWD in */root) cat >/dev/null; echo .; exit 1 ;; esac; exec '$real_sort' \"\$@\""
archive_failure sort
rm "$TMP/bin/sort"
stub zstd 'cat >/dev/null; echo partial; exit 1'
archive_failure zstd
stub zstd cat

# Failure to publish a fully assembled image still removes only its private
# output and leaves the previous image untouched.
stub mv 'exit 1'
if "$TMP/bin/mkinitramfs" -k 3 2>/dev/null; then echo "rename failure went unnoticed"; exit 1; fi
cmp "$TMP/complete.img" "$archive"
is grub initramfs-2.img initramfs-3.img vmlinuz-2
[ -z "$(ls -A "$TMPDIR")" ]
rm "$TMP/bin/mv"
# An unavailable destination must leave the image and the work directory alone.
real_mktemp=$(command -v mktemp)
stub mktemp "case \$* in *initramfs-3.img.new.*) exit 1 ;; esac; exec '$real_mktemp' \"\$@\""
if "$TMP/bin/mkinitramfs" -k 3 2>"$TMP/err"; then echo "destination creation failure went unnoticed"; exit 1; fi
grep -Fq "cannot create the temporary initramfs" "$TMP/err"
cmp "$TMP/complete.img" "$archive"
is grub initramfs-2.img initramfs-3.img vmlinuz-2
[ -z "$(ls -A "$TMPDIR")" ]
rm "$TMP/bin/mktemp"

# The early uncompressed microcode archive must also catch upstream failure.
mkdir -p "$TMP/usr/lib/firmware/intel-ucode" "$TMP/usr/lib/firmware/amd-ucode"
echo intel >"$TMP/usr/lib/firmware/intel-ucode/test.bin"
echo amd >"$TMP/usr/lib/firmware/amd-ucode/microcode_amd_test.bin"
stub find "case \$PWD:\$1 in */early:.) echo .; exit 1 ;; esac; exec '$real_find' \"\$@\""
archive_failure "microcode find" "the microcode archive"
rm "$TMP/bin/find"
# A partially written microcode prefix must not replace the previous image.
stub cpio 'cat >/dev/null; case $PWD in */early) echo part; exit 1 ;; esac; echo archive'
archive_failure "microcode cpio/write" "the microcode archive"

# A constrained TMPDIR can hold the concatenated firmware, but not another
# full early archive. Check the output of the actual early cpio stage.
stub cpio "cat >/dev/null
case \$PWD in
*/early)
	dest=\$(readlink /proc/\$\$/fd/1)
	case \$dest in
	'$TMP/boot/initramfs-3.img.new.'*) ;;
	*) echo 'extra microcode archive in TMPDIR' >&2; exit 1 ;;
	esac ;;
esac
echo archive"
# The concatenated firmware is no longer needed while compressing the root.
stub zstd 'for f in "$TMPDIR"/mkinitramfs.*/early/kernel/x86/microcode/*.bin; do
	[ ! -e "$f" ] || { echo "unused firmware staging file" >&2; exit 1; }
done; cat'
"$TMP/bin/mkinitramfs" -k 3 >/dev/null
[ "$(cat "$archive")" = "$(printf 'archive\narchive')" ]
[ "$(stat -c %a "$archive")" = 600 ]
is grub initramfs-2.img initramfs-3.img vmlinuz-2
[ -z "$(ls -A "$TMPDIR")" ]
echo "kernel hook: ok"
