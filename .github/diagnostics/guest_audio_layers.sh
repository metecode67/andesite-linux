#!/bin/sh
# Disposable Andesite live guest only. No captured speech leaves the VM.
set -u
export LC_ALL=C
work=/tmp/diag-audio-layers
mkdir -p "$work" || exit 1
phase=${1-}
tag=${2-}
case $tag in ''|*[!a-zA-Z0-9-]*) exit 2;; esac
say() { printf 'diag-%s %s\n' "$tag" "$*"; }

graph() {
    if ! command -v pw-dump >/dev/null 2>&1; then
        say "graph=missing-pw-dump"
        return
    fi
    # Bounded graph: only audio node IDs, states and link endpoints, not
    # client metadata, user names, commands, configuration or arbitrary logs.
    timeout 3 pw-dump 2>/dev/null | python3 -c '
import json,re,sys
try:
    objects=json.load(sys.stdin)
except (ValueError, OSError):
    print("graph=unavailable")
    sys.exit(0)
def atom(x):
    return re.sub(r"[^A-Za-z0-9_.:/-]", "_",str(x))[:96]
nodes={}
for obj in objects:
    inf=obj.get("info") or {}
    p=inf.get("props") or {}
    cls=p.get("media.class","")
    if obj.get("type")=="PipeWire:Interface:Node" and cls in ("Audio/Sink","Stream/Output/Audio"):
        nodes[obj.get("id")]=1
        print("node",atom(obj.get("id")),atom(cls),atom(p.get("node.name","?")),atom(inf.get("state","?")))
for obj in objects:
    if obj.get("type")!="PipeWire:Interface:Link": continue
    inf=obj.get("info") or {}
    src=inf.get("output-node-id")
    dst=inf.get("input-node-id")
    if src in nodes or dst in nodes:
        print("link",atom(src),atom(dst),atom(inf.get("state","?")))
' 2>/dev/null | head -n 24 | while IFS= read -r line; do say "$line"; done
}

snap() {
    for p in /proc/asound/card0/pcm*p/sub*/status; do
        [ -r "$p" ] || continue
        say "pcm=${p%/status}"
        awk '/^(state|hw_ptr|appl_ptr|delay|avail|avail_max):/ || /^closed$/ {print}' "$p" |
            head -n 8 | while IFS= read -r line; do say "$line"; done
        awk '/^(access|format|channels|rate|period_size|buffer_size):/ || /^closed$/ {print}' "${p%/status}/hw_params" 2>/dev/null |
            head -n 6 | while IFS= read -r line; do say "$line"; done
    done
    graph
}

if [ "$phase" = init ]; then
    printf '\n'
    say "begin init"
    for tool in aplay wpctl pw-dump spd-say python3; do
        if command -v "$tool" >/dev/null 2>&1; then say "tool=$tool present"; else say "tool=$tool missing"; fi
    done
    # 5 s of 500 Hz at 48 kHz, signed little-endian stereo; no external media.
    python3 - "$work/tone.wav" <<'PY'
import math,struct,sys,wave
period=b"".join(struct.pack("<hh",v,v) for v in
              (int(12000*math.sin(2*math.pi*i/96)) for i in range(96)))
with wave.open(sys.argv[1],"wb") as w:
    w.setparams((2,2,48000,0,"NONE","not compressed"))
    w.writeframes(period*2500)
PY
    rc=$?
    if grep -Eq '^[[:blank:]]*0[[:blank:]].*HDA-Intel' /proc/asound/cards 2>/dev/null &&
       timeout 3 aplay -l 2>/dev/null | grep '^card 0:.*device 0:' >/dev/null; then
        touch "$work/hda00"
        say "HDA-card0-device0=present"
    else
        say "HDA-card0-device0=not-confirmed"
    fi
    timeout 3 wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null | head -n 1 |
        while IFS= read -r line; do say "volume $line"; done
    snap
    say "end init rc=$rc busy=0"
    exit "$rc"
fi

printf '\n'
say "begin $phase"
case $phase in
speech)
    # Bypass Orca, keep the same Speech Dispatcher and native PipeWire output.
    set -- timeout -k 3 35 spd-say -w "Andesite diagnostic. One two three four five. One two three four five. End diagnostic."
    ;;
default)
    # Bypass Speech Dispatcher, exercise the distro's configured ALSA→PW route.
    set -- timeout -k 3 30 aplay -q -D default "$work/tone.wav"
    ;;
pipewire)
    # Explicit ALSA PipeWire PCM, if the default route was wrong or unavailable.
    set -- timeout -k 3 30 aplay -q -D pipewire "$work/tone.wav"
    ;;
direct|direct-off)
    if [ ! -f "$work/hda00" ]; then
        say "skip=no-confirmed-card0-device0"
        say "end $phase rc=125 busy=0"; exit 0
    fi
    if [ "$phase" = direct-off ]; then
        # Only after direct hardware reported EBUSY: this *disposable guest*
        # can switch its verified HDA sink device to the conventional Off
        # profile. Never kill the session, host sound or user processes.
        node=$(timeout 3 wpctl inspect @DEFAULT_AUDIO_SINK@ 2>/dev/null)
        case $node in
            *alsa_output.pci-*analog-stereo*) ;;
            *) say "skip=default-sink-not-HDA"; say "end $phase rc=125 busy=0"; exit 0;;
        esac
        id=$(printf '%s\n' "$node" | sed -n 's/^[[:space:]*]*device[.]id = "\([0-9][0-9]*\)"$/\1/p' | head -n 1)
        case $id in ''|*[!0-9]*) say "skip=no-sink-device-id"; say "end $phase rc=125 busy=0"; exit 0;; esac
        timeout 4 wpctl set-profile "$id" 0 >/dev/null 2>&1
        profile_rc=$?
        say "profile-zero-rc=$profile_rc"
        [ "$profile_rc" = 0 ] ||
            { say "end $phase rc=125 busy=0"; exit 0; }
        sleep 1
        node=$(timeout 3 wpctl inspect @DEFAULT_AUDIO_SINK@ 2>/dev/null)
        case $node in
            *alsa_output.pci-*analog-stereo*) say "profile-zero-analog-still-listed=1";;
            *) say "profile-zero-analog-default-not-listed=1";;
        esac
    fi
    set -- timeout -k 3 30 aplay -q -D plughw:0,0 "$work/tone.wav"
    ;;
*) say "end invalid rc=2 busy=0"; exit 2;;
esac

"$@" >"$work/player.log" 2>&1 &
player=$!
# The stream may disappear as soon as playback ends; sample while active.
sleep 0.2
for n in 1 2 3; do
    say "sample=$n"
    snap
    kill -0 "$player" 2>/dev/null || break
    sleep 1
done
wait "$player"
rc=$?
busy=0
grep -qi 'device or resource busy' "$work/player.log" && busy=1
if [ "$rc" = 0 ]; then
    say "player-status=ok"
elif [ "$busy" = 1 ]; then
    say "player-status=busy"
elif [ "$rc" = 124 ] || [ "$rc" = 137 ]; then
    say "player-status=timeout-or-killed"
elif [ "$rc" = 127 ]; then
    say "player-status=command-missing"
else
    kind=other
    if grep -qi 'unknown pcm' "$work/player.log"; then kind=unknown-pcm
    elif grep -qi 'permission denied' "$work/player.log"; then kind=permission-denied
    elif grep -qi 'no such device' "$work/player.log"; then kind=no-device
    elif grep -qi 'invalid argument' "$work/player.log"; then kind=invalid-argument
    elif grep -qi 'underrun' "$work/player.log"; then kind=underrun
    fi
    say "player-status=$kind"
fi
say "end $phase rc=$rc busy=$busy"
exit 0
