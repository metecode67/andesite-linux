#!/bin/bash
# How long labwc takes until programs can connect, ten times, and its memory. As root: compare.sh ROOT
root=$(realpath "$1")
sync  # what was just installed counts as changed memory until it is on the disk
cat > "$root/tmp/measure" <<'M'
export XDG_RUNTIME_DIR=/tmp/run WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 WLR_XWAYLAND=/usr/bin/Xwayland
mkdir -p /tmp/.X11-unix /tmp/run; chmod 700 /tmp/run
for i in {1..10}; do
	rm -f /tmp/run/wayland-*; s=$(date +%s%N); labwc > /tmp/labwc.log 2>&1 & p=$!
	until [ -S /tmp/run/wayland-0 ]; do :; done
	printf '%d ms  ' $((($(date +%s%N) - s) / 1000000)); sleep .7
	[ "$i" = 10 ] && { echo; grep -E '^(Rss|Pss|Private_Dirty):' /proc/$p/smaps_rollup; ls /tmp/.X11-unix; grep -i xwayland /tmp/labwc.log; }
	kill $p; wait $p 2>/dev/null
done
du -cLb /usr/lib/libxcb*.so.? /usr/lib/libXau.so.6 2>/dev/null | tail -1
M
unshare -m --propagation private bash -c 'mount --rbind /dev "$1/dev"; mount -t proc proc "$1/proc"; mount -t tmpfs tmpfs "$1/run"; exec chroot "$1" /usr/bin/env -i PATH=/usr/bin HOME=/tmp /usr/bin/bash /tmp/measure' _ "$root"
rm -rf "$root"/tmp/{measure,run,labwc.log,.X11-unix}
