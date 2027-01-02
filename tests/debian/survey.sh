#!/bin/bash
# Starts many programs from Debian, several at once, and says which of them open a window.
# As root: tests/debian/survey.sh ROOT LIST, after trial.sh has prepared ROOT (or with PREPARE=1).
# LIST has one package of Debian's on each line, or "package: command" for one without a menu entry.
# On the output: OK, NO WINDOW or ENDED, the package, the seconds until the window, its title.
set -eu
[ "$(realpath "$1")" != / ] || { echo "ROOT is a system that may break, not this one" >&2; exit 2; }
root=$(realpath "$1") list=$(realpath "$2") here=$(realpath "$(dirname "$0")")
# shellcheck source=tests/debian/inside.sh
. "$here/inside.sh"
[ -z "${PREPARE-}" ] || { prepare; inside root 'quarry sync'; }

cat > "$root/home/test/one" <<'X'
#!/usr/bin/python3
# A worker: a compositor of its own, and one program after the other
import atexit, configparser, os, re, shlex, signal, subprocess, sys, time
n = int(sys.argv[1])
home, run = f"/home/test/w{n}", f"/run/user/1000/w{n}"
for d in (home, run, "/home/test/shots"):
    os.makedirs(d, 0o700, exist_ok=True)
env = dict(PATH="/usr/bin", HOME=home, XDG_RUNTIME_DIR=run, LANG="C.UTF-8", USER="test", XDG_SESSION_TYPE="wayland", XDG_CURRENT_DESKTOP="Andesite", WLR_BACKENDS="headless",
           WLR_RENDERER="pixman", WLR_LIBINPUT_NO_DEVICES="1", LIBGL_ALWAYS_SOFTWARE="1", WLR_XWAYLAND="/usr/bin/Xwayland", QT_QPA_PLATFORM="wayland;xcb",
           QT_QPA_PLATFORMTHEME="gtk3", GDK_BACKEND="wayland,x11", SDL_VIDEODRIVER="wayland,x11", ELECTRON_OZONE_PLATFORM_HINT="auto", NO_AT_BRIDGE="1",
           DBUS_SESSION_BUS_ADDRESS=f"unix:path={run}/bus", TERM="dumb", SHELL="/bin/bash")
bus = subprocess.Popen(["dbus-daemon", "--session", f"--address=unix:path={run}/bus", "--nofork"], env=env)
atexit.register(bus.terminate)


def compositor():
    for f in ("wayland-0", "wayland-0.lock", "display"):
        if os.path.exists(f"{run}/{f}"):
            os.unlink(f"{run}/{f}")
    p = subprocess.Popen(["labwc", "-s", f"sh -c 'echo $DISPLAY > {run}/display'"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    end = time.time() + 30
    while not (os.path.exists(f"{run}/bus") and os.path.exists(f"{run}/wayland-0") and os.path.exists(f"{run}/display") and os.path.getsize(f"{run}/display")):
        if p.poll() is not None or time.time() > end:
            p.kill()
            sys.exit(f"worker {n}: the compositor does not start ({p.poll()})")
        time.sleep(.05)
    env.update(WAYLAND_DISPLAY="wayland-0", DISPLAY=open(f"{run}/display").read().strip())
    return p


def command(package):
    """What Start would run: the first entry of the package that is shown."""
    for line in open(f"/var/lib/quarry/installed/debian-{package}/info"):
        if line.startswith("app = "):
            c = configparser.RawConfigParser(strict=False, interpolation=None)
            c.read(f"/usr/share/applications/{line[6:].split(chr(9))[0]}", "utf-8")
            e = c["Desktop Entry"]
            words = [w for w in shlex.split(re.sub(r"%[a-zA-Z]", "", e["exec"])) if w]
            return ["foot", "-e", *words] if e.get("terminal") == "true" else words
    return None


desk = compositor()
for line in open(f"/home/test/list{n}"):
    package, _, words = line.strip().partition(": ")
    try:
        words = shlex.split(words) or command(package)
    except (OSError, KeyError, ValueError) as e:
        print(f"MISSING\t{package}\t-\t{e!r}", flush=True)
        continue
    if not words:
        print(f"MISSING\t{package}\t-\tno menu entry", flush=True)
        continue
    if line.partition(": ")[2].startswith("sh "):  # without a window
        r = subprocess.run(["timeout", "-k5", "60", *words], env=env, cwd=home, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        last = (r.stdout.strip() or "-").splitlines()
        print(f"{f'ENDED {r.returncode}' if r.returncode else 'OK'}\t{package}\t0\t{last[0][:100]}", *(f"    {x[:220]}" for x in last[-25:] if r.returncode), sep="\n", flush=True)
        continue
    log = open(f"/home/test/shots/{package}.log", "wb")
    start, title = time.time(), ""
    try:
        p = subprocess.Popen(words, env=env, cwd=home, stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
    except OSError as e:
        print(f"ENDED\t{package}\t0\t{e}", flush=True)
        continue
    while time.time() < start + 30 and not title:
        time.sleep(.5)
        title = subprocess.run(["wlrctl", "toplevel", "list"], env=env, capture_output=True, text=True).stdout.strip().replace("\n", " | ")
        if p.poll() is not None and time.time() > start + 6:
            break
    took = time.time() - start
    if title:
        time.sleep(4)  # it may fall over now, or show an error
        title = subprocess.run(["wlrctl", "toplevel", "list"], env=env, capture_output=True, text=True).stdout.strip().replace("\n", " | ") or "GONE after " + title
        subprocess.run(["grim", "-s", "0.3", f"/home/test/shots/{package}.png"], env=env, stderr=subprocess.DEVNULL)
    state = "OK" if title and not title.startswith("GONE") else "NO WINDOW" if p.poll() is None else f"ENDED {p.returncode}"
    print(f"{state}\t{package}\t{took:.0f}\t{title[:100]}", flush=True)
    if state != "OK":
        text = open(log.name, errors="replace").read().splitlines()
        for x in [x for x in text if x.strip() and not re.search("(?i)fontconfig|dconf|a11y", x)][-6:]:
            print(f"    {x[:220]}", flush=True)
    desk.terminate()  # nothing of one program is left for the next, its X server included
    try:
        desk.wait(5)
    except subprocess.TimeoutExpired:
        desk.kill()
        desk.wait()
    for signum in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(p.pid, signum)
        except ProcessLookupError:
            pass
        time.sleep(.3)
    p.wait()
    desk = compositor()
desk.kill()
X
chmod 755 "$root/home/test/one"
grep -vE '^(#|$)' "$list" > "$root/home/test/list"
# One after the other, so that one that cannot be installed does not stop the rest
packages=$(sed -n 's/^\([a-z0-9][a-z0-9+.-]*\).*/debian-\1/p' "$root/home/test/list" | sort -u | tr '\n' ' ')
inside root "quarry --yes install debian-wlrctl $packages > /tmp/install.log 2>&1 && echo 'All installed together' || {
	grep -E '^(error|quarry-debian)' /tmp/install.log | head -20
	for p in debian-wlrctl $packages; do quarry --yes install \$p > /tmp/install.log 2>&1 || echo \"CANNOT INSTALL \$p: \$(grep -hE '^(error|quarry-debian)|conflict|belongs|both' /tmp/install.log | head -5 | tr '\n' ' ')\"; done; }
	quarry list | grep -c debian-; df -m / | tail -1; quarry verify | tail -8; rm -f /tmp/install.log"
rm -rf "$root"/home/test/{shots,w[0-9]*}
split -n "r/${WORKERS:-4}" -a 1 --numeric-suffixes=0 "$root/home/test/list" "$root/home/test/list"
chown -R 1000:1000 "$root/home/test"
inside test "for i in $(seq -s ' ' 0 $((${WORKERS:-4} - 1))); do python3 ./one \$i & all=\"\$all \$!\"; done; bad=0; for p in \$all; do wait \$p || bad=1; done; exit \$bad"
