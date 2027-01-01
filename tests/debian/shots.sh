#!/bin/bash
# Starts each program of the list "NAME SECONDS COMMAND" under a headless labwc and takes a picture.
export XDG_RUNTIME_DIR=/run/user/1000 LANG=C.UTF-8 XDG_SESSION_TYPE=wayland XDG_CURRENT_DESKTOP=wlroots
export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1
# As in src/shell/shell/session.c
export WLR_XWAYLAND=/usr/bin/Xwayland QT_QPA_PLATFORM='wayland;xcb' GDK_BACKEND=wayland,x11 SDL_VIDEODRIVER=wayland,x11 ELECTRON_OZONE_PLATFORM_HINT=auto
dbus-daemon --session --address=unix:path=$XDG_RUNTIME_DIR/bus --fork
export DBUS_SESSION_BUS_ADDRESS=unix:path=$XDG_RUNTIME_DIR/bus
labwc > ~/labwc.log 2>&1 & compositor=$!
for _ in {1..40}; do
	[ -S $XDG_RUNTIME_DIR/wayland-0 ] && break
	sleep .1
done
export WAYLAND_DISPLAY=wayland-0
for x in /tmp/.X11-unix/X*; do
	[ -S "$x" ] && export DISPLAY=":${x##*X}"
done
grep Pss: /proc/$compositor/smaps_rollup
mkdir -p ~/shots
while read -r name secs cmd; do
	[ -n "$name" ] || continue
	setsid bash -c "$cmd" > ~/shots/"$name".log 2>&1 & p=$!
	sleep "$secs"
	grim ~/shots/"$name".png
	echo "$name $(stat -c %s ~/shots/"$name".png) bytes, alive: $(kill -0 $p 2>/dev/null && echo yes || echo no)"
	grep -viE 'dbus|a11y|fontconfig|^$' ~/shots/"$name".log | tail -3 | cut -c1-180
	kill -- -$p 2>/dev/null
	sleep .5
	kill -9 -- -$p 2>/dev/null
done
kill $compositor
