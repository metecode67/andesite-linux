#!/bin/bash
# Exercise the installed command against POSIX df output, without any mounts.
set -eu
fetch=$1
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cat > "$tmp/df" <<'DF'
#!/bin/sh
printf '%s\n' 'Filesystem 1024-blocks Used Available Capacity Mounted on' "$DISK_ROW"
exit "${DISK_STATUS:-0}"
DF
chmod +x "$tmp/df"
export PATH="$tmp:$PATH" NO_COLOR=1 TERM=dumb

expect_disk() {
	export DISK_ROW=$1 DISK_STATUS=${3:-0}
	output=$(bash "$fetch" --no-logo)
	# Disk label's existing padding is part of the displayed row.
	if [[ -n $2 ]]; then
		grep -Fxq "Disk /   $2" <<< "$output" || { printf '%s\n' "$output" >&2; exit 1; }
	else
		if grep -q '^Disk / ' <<< "$output"; then
			printf 'Unexpected disk report:\n%s\n' "$output" >&2
			exit 1
		fi
	fi
}

expect_disk 'rootfs 10485760 5242880 5242880 50% /' '5.0 GiB of 10.0 GiB'
expect_disk 'nas:/root volume 10485760 5242880 5242880 50% /' '5.0 GiB of 10.0 GiB'
expect_disk 'nas:/volume 2026 10485760 5242880 5242880 50% /' '5.0 GiB of 10.0 GiB'
expect_disk 'rootfs 10485760 0000000 10485760 0% /' '0.0 GiB of 10.0 GiB'
expect_disk 'rootfs 10485760 - 5242880 50% /' ''
expect_disk 'rootfs 10485760 5242880 5242880 50% /' '' 1
