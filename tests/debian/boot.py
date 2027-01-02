#!/usr/bin/env python3
"""Programs from Debian and AppImages in a started Andesite: found, installed and opened in Software.

  python3 -B tests/debian/boot.py ISO REPO OUT    REPO is build/repo, where quarry-debian is; pictures go to OUT

Needs QEMU, KVM and the network. Like trial.sh this is for changes of this part, not for every pull request."""
import argparse
import functools
import hashlib
import http.server
import json
import platform
from pathlib import Path
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import threading
import time
from urllib.parse import unquote, urlsplit

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "boot"))
from vm import VM, Failure, SLOW  # noqa: E402

GITHUB = "https://github.com/"
IMAGES = {"LocalSend": "localsend/localsend/releases/download/v1.17.0/LocalSend-1.17.0-linux-x86-64.AppImage",
          "KeePassXC": "keepassxreboot/keepassxc/releases/download/2.7.9/KeePassXC-2.7.9-x86_64.AppImage",
          "Joplin": "laurent22/joplin/releases/download/v3.3.13/Joplin-3.3.13.AppImage"}
DEB = "VSCodium/vscodium/releases/download/1.105.17075/codium_1.105.17075_amd64.deb"  # an Electron program
# package, command, seconds until it is there
PROGRAMS = (("gimp", "gimp", 25), ("vlc", "vlc tone.wav", 8), ("libreoffice-writer", "soffice --writer", 20), ("inkscape", "inkscape", 20),
            ("chromium", "chromium --no-first-run about:version", 15), ("featherpad", "featherpad", 6), ("xterm", "xterm -e top", 5))

# F4 is a separate, manual evidence collection run, not another window-count test.
# package / executable candidates / initial observation time (KVM seconds)
F4 = {"gnome-disks": ("gnome-disk-utility", ("gnome-disks",), 15),
      "easyeffects": ("easyeffects", ("easyeffects",), 15),
      "frozen-bubble": ("frozen-bubble", ("frozen-bubble",), 20),
      "extreme-tux-racer": ("extremetuxracer", ("etr", "extremetuxracer"), 25),
      "warzone2100": ("warzone2100", ("warzone2100",), 30),
      "gnuradio": ("gnuradio", ("gnuradio-companion",), 35),
      "cura": (None, ("andesite-appimage",), 45)}
F4_SOUND = ("-audiodev", "none,id=f4", "-device", "intel-hda",
            "-device", "hda-output,audiodev=f4")


class F4Blocked(Failure):
    """A completed command or known prerequisite failed; other apps can still be tried."""


def f4_guest_command(vm, command, timeout):
    # A normal command failure is evidence. A lost/timed-out serial shell is
    # not safe to continue using: the previous install might still be running.
    out = vm.run(command + '; rc=$?; printf "\\nF4-command-exit=%s\\n" "$rc"', timeout)
    match = re.search(r"(?:^|\n)F4-command-exit=(\d+)\Z", out)
    if not match:
        raise Failure("no F4 command status from the guest")
    if match[1] != "0":
        raise F4Blocked(f"guest command exited {match[1]}: {out[:match.start()][-1500:]}")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def regular(path):
    return path.is_file() and not path.is_symlink()


def f4_inputs(a):
    """Reject incomplete inputs before starting a guest; hashes are caller-supplied evidence."""
    if not re.fullmatch(r"[0-9a-f]{40}", a.trial_pin or ""):
        raise ValueError("--trial-pin must be the exact image source commit")
    if not all(regular(p) for p in (a.iso, a.repo / "andesite.db", a.repo / "andesite.db.sig")):
        raise ValueError("F4 needs a regular ISO and matching signed repository (andesite.db and .sig)")
    if not any(regular(p) for p in a.repo.glob("quarry-debian-*.qpk")):
        raise ValueError("the matching repository has no quarry-debian package")
    hashes = {"iso": digest(a.iso), "repo_index": digest(a.repo / "andesite.db"),
              "repo_signature": digest(a.repo / "andesite.db.sig")}
    if hashes["iso"] != a.iso_sha256 or hashes["repo_index"] != a.repo_index_sha256:
        raise ValueError("ISO/repository index digest does not match the supplied trial evidence")
    if bool(a.cura_appimage) != bool(a.cura_sha256):
        raise ValueError("give both --cura-appimage and --cura-sha256, or neither")
    if a.cura_appimage:
        if not regular(a.cura_appimage) or digest(a.cura_appimage) != a.cura_sha256:
            raise ValueError("Cura AppImage digest does not match the supplied free fixture")
        hashes["cura"] = a.cura_sha256
    return {"source_commit_declared": a.trial_pin, "sha256": hashes,
            "selected": list(dict.fromkeys(a.f4_app or F4)),
            "vm": {"cpu": 2, "ram_mib": 10240, "vga": "virtio (no virgl)",
                   "audio": "Intel HDA, QEMU none backend; no audible-output assertion",
                   "acceleration": "KVM" if SLOW == 1 else "TCG"},
            "host": {"system": platform.system(), "machine": platform.machine(),
                     "kernel": platform.release()},
            "isolation": ("disposable live guest; app starts with live UID, which has passwordless doas; "
                          "apps of that UID can also write the guest serial evidence channel"),
            "meaning": "observations only; screenshots and last words need review, not a compatibility pass"}


def f4_server(repo, cura):
    """Serve only the matching local index, signature, package files and optional fixture."""
    files = {p.name: p for p in repo.glob("*.qpk") if regular(p)}
    for name in ("andesite.db", "andesite.db.sig"):
        files[name] = repo / name
    if cura:
        files["f4-cura.AppImage"] = cura

    class Handler(http.server.BaseHTTPRequestHandler):
        def send_file(self, body):
            name = unquote(urlsplit(self.path).path).removeprefix("/")
            path = files.get(name)
            if path is None or not regular(path):
                self.send_error(404)
                return
            with path.open("rb") as stream:
                self.send_response(200)
                self.send_header("Content-Length", str(path.stat().st_size))
                self.end_headers()
                if body:
                    shutil.copyfileobj(stream, self.wfile)

        def do_GET(self):
            self.send_file(True)

        def do_HEAD(self):
            self.send_file(False)

        def log_message(self, *_):
            pass

    return http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)


def f4_context(vm, graphics=False):
    # Read-only observations; a present stream/card is not proof of audible sound.
    extra = ("; if command -v glxinfo >/dev/null; then timeout 8 glxinfo -B; "
             "else echo glxinfo-not-installed; fi") if graphics else ""
    return vm.run("uname -m; uname -r; cat /proc/asound/cards; "
                  "echo UDisks2; timeout 5 gdbus call --system --dest org.freedesktop.DBus "
                  "--object-path /org/freedesktop/DBus --method org.freedesktop.DBus.NameHasOwner org.freedesktop.UDisks2; "
                  "echo PipeWire; timeout 5 wpctl status | head -n 60; echo Xwayland; pgrep -l Xwayland" + extra,
                  check=False)[-6000:]


def f4_picture(vm, path):
    """Keep the VM subdirectory and actual screenshot format in the manifest.

    >>> from types import SimpleNamespace
    >>> vm = SimpleNamespace(dir=Path("/out/foreign-f4"))
    >>> f4_picture(vm, vm.dir / "before.png")
    'foreign-f4/before.png'
    >>> f4_picture(vm, vm.dir / "second.ppm")
    'foreign-f4/second.ppm'
    """
    return str(path.relative_to(vm.dir.parent))


def f4_save(out, record):
    """Replace the previous observation only after the new one is complete."""
    pending = out / "f4-observations.json.tmp"
    pending.write_text(json.dumps(record, indent=2) + "\n")
    pending.replace(out / "f4-observations.json")


def f4_observe(vm, name, command, seconds, state=None, save=lambda: None):
    """A disposable user's isolated command; record observations rather than declaring it works."""
    state = {} if state is None else state
    state.update(command=command, observations=[])
    save()
    work = "/tmp/andesite-f4-" + name
    q = shlex.quote(work)
    wrapper = 'd=$1; shift; echo $$ > "$d/group"; "$@" >"$d/app.log" 2>&1; echo $? > "$d/exit"'
    vm.run(f"mkdir {q}")
    before = vm.screenshot(name + "-before")
    state["before"] = f4_picture(vm, before)
    save()
    vm.run("(setsid sh -c " + shlex.quote(wrapper) + " f4 " + q + " " +
           shlex.join(command) + " </dev/null >/dev/null 2>&1 &)")
    launch_time = time.monotonic()
    group = vm.run(f"for n in 1 2 3 4 5; do test -s {q}/group && break; sleep 1; done; cat {q}/group", 10)
    # Capture the exact session ID once, rather than reread a file which a
    # same-UID application could later change.
    if not re.fullmatch(r"[1-9][0-9]{0,9}", group) or not 2 <= int(group) < 2**31:
        raise Failure(f"{name}: no valid launch group")
    state["launch_group"] = int(group)
    save()
    failed = False
    try:
        # Observe again after the first window, including GNU Radio's later crash.
        for number, delay in enumerate((seconds, 15), 1):
            time.sleep(delay * SLOW)
            picture = vm.screenshot(f"{name}-{number}")
            observation = {"after_seconds": round(time.monotonic() - launch_time, 1),
                           "picture": f4_picture(vm, picture)}
            state["observations"].append(observation)
            save()
            observation["launcher"] = vm.run(f"if test -f {q}/exit; then printf 'launcher-exit='; cat {q}/exit; "
                                             f"elif kill -0 {group} 2>/dev/null; "
                                             "then echo launcher-active; else echo launcher-unobserved; fi", check=False)
            save()
            observation["last_words"] = vm.run(f"tail -n 40 {q}/app.log | tail -c 4096", check=False)
            save()
            observation["services"] = f4_context(vm, graphics=name == "cura" and number == 2)
            save()
    except BaseException:
        failed = True
        raise
    finally:
        # Stop only this launch's session/process group, never a general pkill pattern.
        try:
            state["cleanup"] = vm.run(f"p={group}; if kill -0 -- \"-$p\" 2>/dev/null; then "
                                     "if kill -TERM -- \"-$p\" 2>/dev/null; then "
                                     "for n in 1 2 3; do kill -0 -- \"-$p\" 2>/dev/null || break; sleep 1; done; "
                                     "if kill -0 -- \"-$p\" 2>/dev/null; then echo term-pending; else echo group-stopped; fi; "
                                     "else echo term-failed; fi; else echo group-gone; fi",
                                     check=False)
            save()
            if state["cleanup"] not in ("group-stopped", "group-gone"):
                state["cleanup_blocked"] = "launch group not confirmed stopped"
                save()
                if not failed:
                    raise Failure(f"{name}: launch group not confirmed stopped")
        except (Failure, OSError) as e:
            state["cleanup_blocked"] = str(e)[-1800:]
            save()
            if not failed:
                raise
    return state


def f4_wait_desktop(vm):
    """Use color count and splash state from a single frame.

    A colorful splash followed by a plain console must not look like a desktop.
    The mocked screenshots exercise the real VM predicates without starting QEMU.

    >>> from unittest.mock import Mock, patch
    >>> w, h = 97, 256
    >>> desktop = b"".join(bytes([y]) * (3 * w) for y in range(h))
    >>> splash = bytearray(desktop)
    >>> middle = (h * 105 // 800 * w + w // 2) * 3
    >>> splash[middle:middle + 3] = bytes([240, 130, 25])
    >>> guest = VM.__new__(VM)
    >>> frames = (bytes(splash), bytes(len(desktop)), desktop)
    >>> guest._screen = Mock(side_effect=[(w, h, p) for p in frames])
    >>> guest.proc = Mock(); guest.proc.poll.return_value = None
    >>> guest.screenshot = lambda name: (name, guest._screen.call_count)
    >>> with patch("time.sleep"):
    ...     f4_wait_desktop(guest)
    ('0-desktop', 3)
    """
    return vm.wait_picture("0-desktop", 120, at_least=200, skip_splash=True)


def f4_main(a):
    record = f4_inputs(a)
    if a.f4_plan:
        print(json.dumps(record, indent=2))
        print("Preflight only: no guest or application was started.")
        return 0
    a.out.mkdir(parents=True, exist_ok=False)  # never overwrite earlier evidence
    record["applications"] = {}
    record["completed"] = False

    def save():
        f4_save(a.out, record)

    def say(text):
        print(f"[{time.strftime('%H:%M:%S')}] {text}", flush=True)

    save()
    server = None
    try:
        for tool in ("qemu-system-x86_64", "xorriso"):
            if not shutil.which(tool):
                raise Failure(f"missing host tool: {tool}")
        record["host"]["qemu"] = subprocess.check_output(["qemu-system-x86_64", "--version"], text=True).splitlines()[0]
        listing = subprocess.check_output(["xorriso", "-indev", str(a.iso.resolve()), "-find",
                                           "/andesite/repo", "-name", "*.qpk"], text=True)
        if "andesite-shell" not in listing:
            raise Failure("F4 requires the Desktop image")
        server = f4_server(a.repo, a.cura_appimage)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        with VM(a.out.resolve(), "foreign-f4", uefi=True, iso=str(a.iso.resolve()),
                memory=10240, cpus=2, log=say, extra=F4_SOUND) as vm:
            vm.wait_picture("grub", 90)
            vm.key("ret")
            record["desktop"] = f4_picture(vm, f4_wait_desktop(vm))
            save()
            # Only the fresh live guest's serial port is changed. The shell
            # starts as the live UID, which can request passwordless doas.
            vm.key("meta_l", "ret")
            time.sleep(4 * SLOW)
            # A generic graphical frame can be transitional. Prove that a
            # terminal actually accepts keyboard input before configuring it.
            marker = "f4-terminal-" + secrets.token_hex(8)
            vm.type(f"doas sh -c 'printf \"\\n{marker}\\n\" >/dev/ttyS0'\n")
            vm.expect(rf"^{marker}$", 30)
            vm.type('doas chown "$(id -u):$(id -g)" /dev/ttyS0 && doas chmod 600 /dev/ttyS0 && '
                    '(setsid bash -i </dev/ttyS0 >/dev/ttyS0 2>&1 &); exit\n')
            time.sleep(3 * SLOW)
            vm.prepare_shell()
            vm.run('test "$(id -u)" != 0')
            record["guest_uid"] = vm.run("id")
            vm.run("doas rm -f /etc/quarry.d/0-medium.repo")
            vm.run("pkill -x andesite-welcom || true")
            # Unlike the older broad trial, do not accept an unsigned/mismatched local repository.
            vm.run(f"printf 'url = http://10.0.2.2:{server.server_port}\\nsignature = required\\n' | "
                   "doas tee /etc/quarry.d/andesite.repo >/dev/null && doas quarry sync", 180)
            vm.run("doas quarry --yes install quarry-debian && doas quarry sync", 300)
            record["guest"] = f4_context(vm)
            record["distribution"] = vm.run("cat /etc/quarry-debian.conf | head -n 20", check=False)
            record["quarry_debian"] = vm.run("quarry list | grep '^quarry-debian '", check=False)
            save()
            for name in record["selected"]:
                package, candidates, seconds = F4[name]
                state = record["applications"][name] = {}
                save()
                try:
                    if package:
                        f4_guest_command(vm, f"doas quarry --yes install debian-{package}", 600)
                        command = vm.run("for c in " + shlex.join(candidates) +
                                         '; do if command -v "$c" >/dev/null 2>&1; then echo "$c"; break; fi; done')
                        if command not in candidates:
                            raise F4Blocked(f"installed package, no known executable ({', '.join(candidates)})")
                        args = [command]
                    else:
                        if not a.cura_appimage:
                            raise F4Blocked("no explicitly supplied SHA-pinned free Cura AppImage")
                        f4_guest_command(vm, "doas quarry --yes install debian-runtime", 600)
                        f4_guest_command(vm, f"curl --fail --silent --show-error --max-time 300 -o /tmp/f4-cura.AppImage "
                                         f"http://10.0.2.2:{server.server_port}/f4-cura.AppImage && "
                                         f"printf '%s  /tmp/f4-cura.AppImage\\n' {shlex.quote(a.cura_sha256)} | sha256sum -c", 360)
                        args = ["andesite-appimage", "start", "/tmp/f4-cura.AppImage"]
                    f4_observe(vm, name, args, seconds, state, save)
                    if package:
                        state["installed"] = vm.run(
                            f"quarry list | grep '^debian-{package} '", check=False)
                    say(f"{name}: observations saved (not a compatibility verdict)")
                except F4Blocked as e:
                    state["blocked"] = str(e)[-1800:]
                    say(f"{name}: blocked")
                except (Failure, OSError) as e:
                    state["blocked"] = str(e)[-1800:]
                    # Abort the suite rather than starting another package
                    # manager or GUI command on a lost guest/session.
                    raise
                save()
            vm.send("doas poweroff\n")
            vm.wait_off(90)
            record["completed"] = True
    except (Failure, OSError, subprocess.SubprocessError) as e:
        record["blocked"] = str(e)[-1800:]
        say(record["blocked"])
    finally:
        if server:
            server.shutdown()
            server.server_close()
        save()
    return int(not record["completed"] or any("blocked" in x for x in record["applications"].values()))


def main(iso, repo, out):
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *_):
            pass

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=repo))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    bad = []

    def say(text):
        print(f"[{time.strftime('%H:%M:%S')}] {text}", flush=True)

    with VM(Path(out), "foreign", uefi=True, iso=iso, memory=10240, log=say) as vm:
        vm.wait_picture("grub", 90)
        vm.key("ret")
        end = time.time() + 120 * SLOW
        while vm.colors("probe") < 200 or vm.is_splash():
            if time.time() > end:
                raise Failure("no desktop")
            time.sleep(2)
        time.sleep(6)
        vm.screenshot("0-desktop")
        # A shell of this session on the serial line
        vm.key("meta_l", "ret")
        time.sleep(4)
        vm.type("doas chmod 666 /dev/ttyS0; setsid bash -i </dev/ttyS0 >/dev/ttyS0 2>&1 & disown; exit\n")
        time.sleep(3)
        vm.prepare_shell()

        def wait(what, test, seconds):
            end, start = time.time() + seconds, time.time()
            while time.time() < end:
                if vm.run(f"({test}) >/dev/null 2>&1 && echo yes", check=False) == "yes":
                    say(f"{what}: {time.time() - start:.0f} s")
                    return True
                time.sleep(2)
            say(f"{what}: NOT after {seconds} s")
            bad.append(what)
            return False

        def show(name, command, seconds, close=True):
            vm.run(f"(setsid {command} >/tmp/log 2>&1 &)")
            time.sleep(seconds)
            vm.screenshot(name)
            if close:
                vm.key("alt", "f4")
                time.sleep(1.5)

        say("before: " + vm.run("echo DISPLAY=$DISPLAY; ls /tmp/.X11-unix; pgrep -l -i xwayland; grep Pss: /proc/$(pidof labwc)/smaps_rollup; "
                                "command -v quarry-debian; free -m | sed -n 2p; cat /proc/uptime", check=False))
        vm.run("doas rm -f /etc/quarry.d/0-medium.repo; pkill andesite-welcom", check=False)
        vm.run(f"printf 'url = http://10.0.2.2:{server.server_port}\\nsignature = optional\\n' | doas tee /etc/quarry.d/andesite.repo >/dev/null; doas env QUARRY_AUTOMATIC=1 quarry sync", 120)
        if vm.run("command -v quarry-debian >/dev/null && ! test -e /var/cache/quarry-debian/catalogue.db && echo yes", check=False) != "yes":
            say("it should be here, without a list")
            bad.append("installed at first")
        show("1-software", "andesite-software", 5, close=False)
        vm.click(0.769, 0.3225)  # Load List
        time.sleep(2)
        vm.screenshot("2-loading")
        if not wait("list loaded in Software", "test -s /var/cache/quarry-debian/catalogue.db", 90):
            vm.run("doas quarry sync", 180)
        time.sleep(4)
        vm.screenshot("3-loaded")
        show("4-gimp-page", "andesite-software --details debian-gimp", 5, close=False)
        vm.key("ret")  # Install has the focus
        time.sleep(6)
        vm.screenshot("5-installing")
        if wait("GIMP installed in Software", "command -v gimp", 240):
            time.sleep(5)
            vm.screenshot("6-installed")
            vm.key("ret")  # and now Open
            time.sleep(25)
            vm.screenshot("7-opened")
            vm.run("pkill gimp", check=False)
        vm.run("pkill andesite-softwa", check=False)
        names = " ".join("debian-" + p for p, _, _ in PROGRAMS)
        say(vm.run(f"time doas quarry --yes install {names} debian-runtime 2>&1 | tail -3; df -m / | tail -1; quarry list | grep -c debian-", 600, check=False)[-700:])
        vm.run("python3 -c \"import wave,struct,math; w=wave.open('tone.wav','wb'); w.setparams((1,2,48000,0,'NONE','')); "
               "w.writeframes(b''.join(struct.pack('<h',int(9000*math.sin(i/17))) for i in range(48000*20)))\"", check=False)
        for package, command, seconds in PROGRAMS:
            show(f"8-{package}", command, seconds, close=False)
            say(f"{package}: " + vm.run("pgrep -l -i xwayland; wpctl status | grep -iE 'vlc' | head -2; tail -n 2 /tmp/log | cut -c1-200", check=False).replace("\n", " | "))
            vm.run(f"pkill -f {command.split()[0]}", check=False)
            time.sleep(1)
        vm.run(f"curl -fsSL -o codium.deb {GITHUB}{DEB}", 180)
        show("9-deb-page", "andesite-software ~/codium.deb", 6, close=False)
        vm.key("ret")  # Install
        if wait("VSCodium installed from a .deb file", "test -e /usr/share/applications/codium.desktop", 90):
            time.sleep(3)
            vm.screenshot("9-deb-installed")
            show("9-deb", "codium", 20, close=False)
            say("VSCodium: " + vm.run("tail -n 3 /tmp/log | cut -c1-200; codium --version | head -1", check=False).replace("\n", " | "))
        vm.run("pkill andesite-softwa; pkill -f share/codium", check=False)
        for name, address in IMAGES.items():
            vm.run(f"curl -fsSL -o {name}.AppImage {GITHUB}{address}", 180)
            show(f"9-{name}-page", f"andesite-appimage open ~/{name}.AppImage", 5, close=False)
            vm.key("ret")  # Add to Start
            if wait(f"{name} added to Start", f"test -e ~/.local/share/applications/appimage-{name.lower()}.desktop", 60):
                time.sleep(3)
                vm.screenshot(f"9-{name}-added")
                show(f"9-{name}", f"andesite-appimage open ~/{name}.AppImage", 15, close=False)
                say(f"{name}: " + vm.run("pgrep -l -i xwayland; tail -n 2 /tmp/log | cut -c1-200", check=False).replace("\n", " | "))
            vm.run("pkill andesite-softwa; pkill -f appimages/", check=False)
            time.sleep(1)
        vm.key("meta_l")
        time.sleep(2)
        vm.screenshot("10-start")
        vm.key("esc")
        say(vm.run(f"time doas quarry --yes remove --autoremove {names} debian-codium debian-runtime 2>&1 | tail -2; quarry list | grep -c debian-; "
                   "ls /usr/lib/x86_64-linux-gnu /lib64/ld-linux* /usr/lib/locale; doas quarry verify | tail -3", 300, check=False)[-900:])
        vm.send("doas poweroff\n")
        vm.wait_off(90)
    print("Problems:", ", ".join(bad) or "none")
    return bool(bad)


def cli():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("repo", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--f4", action="store_true", help="started-system observations for apps the survey could not judge")
    parser.add_argument("--f4-plan", action="store_true", help="verify F4 inputs only; do not start any guest")
    parser.add_argument("--f4-app", action="append", choices=F4, help="collect only these F4 apps (repeatable)")
    parser.add_argument("--trial-pin", help="actual source commit of the matching trial, recorded as supplied")
    parser.add_argument("--iso-sha256")
    parser.add_argument("--repo-index-sha256")
    parser.add_argument("--cura-appimage", type=Path, help="explicitly supplied free Cura AppImage")
    parser.add_argument("--cura-sha256")
    a = parser.parse_args()
    if a.f4 or a.f4_plan:
        try:
            return f4_main(a)
        except (ValueError, OSError) as e:
            parser.error(str(e))
    if any((a.f4_app, a.trial_pin, a.iso_sha256, a.repo_index_sha256, a.cura_appimage, a.cura_sha256)):
        parser.error("F4 input options require --f4 or --f4-plan")
    return main(str(a.iso), str(a.repo), str(a.out))


if __name__ == "__main__":
    sys.exit(cli())
