"""A QEMU virtual machine with a serial console and a screen, for the boot tests."""
from contextlib import ExitStack, suppress
import json
import os
import re
import select
import shlex
import shutil
import socket
import subprocess
import tempfile
import time
from pathlib import Path

OVMF = [("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
        ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
        ("/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"),
        ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd")]
KVM = os.access("/dev/kvm", os.W_OK) and not os.environ.get("ANDESITE_NO_KVM")
# Everything is many times slower without KVM.
SLOW = 1 if KVM else 6
KEYS = {" ": "spc", "\n": "ret", "\r": "ret", "\t": "tab", "-": "minus", "=": "equal", ".": "dot",
        ",": "comma", "/": "slash", ";": "semicolon", "'": "apostrophe", "\\": "backslash",
        "[": "bracket_left", "]": "bracket_right", "`": "grave_accent"}
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7", "*": "8", "(": "9",
           ")": "0", "_": "minus", "+": "equal", ":": "semicolon", '"': "apostrophe", "?": "slash",
           ">": "dot", "<": "comma", "|": "backslash", "{": "bracket_left", "}": "bracket_right",
           "~": "grave_accent"}


class Failure(Exception):
    pass


def drive_path(path):
    """QEMU separates -drive options with commas. A literal comma is doubled."""
    return os.fspath(path).replace(",", ",,")


class VM:
    def __init__(self, work, name, uefi=False, iso=None, usb=None, disks=(), memory=2048, vga="virtio", log=print,
                 extra=(), *, cpus=2):
        self.dir = Path(work) / name
        self.dir.mkdir(parents=True, exist_ok=True)
        self.name, self.log = name, log
        self.buf = ""
        cmd = ["qemu-system-x86_64", "-machine", "q35", "-m", str(memory), "-smp", str(cpus), "-display", "none", "-no-reboot",
               # QEMU 8.2 emulates AVX2 gather loads wrongly now and then: Mesa's llvmpipe crashes, and with it pages with WebGL.
               "-cpu", "host" if KVM else "max,avx2=off", "-accel", "kvm" if KVM else "tcg,thread=multi",
               "-vga", vga,
               "-device", "virtio-rng-pci", "-nic", "user,model=virtio-net-pci",
               "-device", "qemu-xhci", "-device", "usb-tablet"]
        if uefi:
            code, var = next((p for p in OVMF if all(os.path.isfile(f) for f in p)), (None, None))
            if not code:
                raise Failure("OVMF is not installed on this host")
            self.vars = self.dir / "vars.fd"
            shutil.copy(var, self.vars)
            cmd += ["-drive", f"if=pflash,format=raw,readonly=on,file={drive_path(code)}",
                    "-drive", f"if=pflash,format=raw,file={drive_path(self.vars)}"]
        order = 1
        if iso:
            cmd += ["-drive", f"if=none,id=cd,media=cdrom,readonly=on,file={drive_path(iso)}",
                    "-device", f"ide-cd,drive=cd,bootindex={order}"]
            order += 1
        if usb:
            cmd += ["-drive", f"if=none,id=stick,format=raw,readonly=on,file={drive_path(usb)}",
                    "-device", f"usb-storage,drive=stick,removable=on,bootindex={order}"]
            order += 1
        for i, d in enumerate(disks):
            cmd += ["-drive", f"if=none,id=hd{i},format=qcow2,file={drive_path(d)},discard=unmap,cache=unsafe",
                    "-device", f"virtio-blk-pci,drive=hd{i},bootindex={order + i}"]
        # AF_UNIX has a short path limit. Logs and screenshots can be in a
        # deeply nested build directory, but control sockets must not be.
        with ExitStack() as resources:
            sockets = Path(resources.enter_context(tempfile.TemporaryDirectory(prefix="andesite-vm-", dir="/tmp")))
            ser, qmp = sockets / "serial.sock", sockets / "qmp.sock"
            cmd += ["-serial", f"unix:{ser},server=on,wait=off", "-qmp", f"unix:{qmp},server=on,wait=off", *extra]
            (self.dir / "command").write_text(shlex.join(map(str, cmd)) + "\n")
            self.serial_log = resources.enter_context(open(self.dir / "serial.log", "ab"))
            self.err = resources.enter_context(open(self.dir / "qemu.err", "wb"))
            self.launch_time = time.monotonic()
            self.proc = subprocess.Popen(list(map(str, cmd)), stdin=subprocess.DEVNULL, stdout=self.err, stderr=self.err)
            resources.callback(self._stop)
            self.ser = resources.enter_context(self._connect(ser))
            self.qmp = resources.enter_context(self._connect(qmp))
            self.qmp.settimeout(30 * SLOW)
            self.qmp_file = self.qmp.makefile("rw")
            resources.callback(self._close_monitor)
            if not self.qmp_file.readline():
                raise Failure(f"{self.name}: qemu closed the monitor during startup")
            self.command("qmp_capabilities")
            self.resources = resources.pop_all()

    def _qemu_err(self):
        try:
            with (self.dir / "qemu.err").open("rb") as log:
                size = log.seek(0, os.SEEK_END)
                log.seek(max(0, size - 2048))
                text = log.read(2048).decode(errors="replace").strip()
        except OSError:
            text = ""
        return text[-500:] or "no output"

    def _connect(self, path):
        # Without KVM startup is many times slower; a fixed ten seconds is not
        # enough when the machine is busy or UEFI initializes slowly.
        timeout = 10 * SLOW
        end = time.time() + timeout
        while time.time() < end:
            s = socket.socket(socket.AF_UNIX)
            try:
                s.connect(str(path))
                return s
            except OSError:
                s.close()
                if self.proc.poll() is not None:
                    raise Failure(f"{self.name}: qemu ended: {self._qemu_err()}") from None
                time.sleep(0.1)
        raise Failure(f"{self.name}: no connection to qemu after {timeout} s: {self._qemu_err()}")

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        self.resources.close()

    def _close_monitor(self):
        # Flushing the rest of a command can fail if the guest has already exited.
        with suppress(OSError):
            self.qmp_file.close()

    def _stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()

    # --- monitor ---

    def command(self, name, **args):
        self.qmp_file.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.qmp_file.flush()
        while True:
            line = self.qmp_file.readline()
            if not line:
                raise Failure(f"{self.name}: qemu is gone")
            r = json.loads(line)
            if "error" in r:
                raise Failure(f"{self.name}: {name}: {r['error']['desc']}")
            if "return" in r:
                return r["return"]

    def key(self, *names):
        self.command("send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(0.05 * SLOW)

    def type(self, text):
        keys = []
        for c in text:
            if c in KEYS:
                keys.append((KEYS[c],))
            elif c in SHIFTED:
                keys.append(("shift", SHIFTED[c]))
            elif c.isascii() and c.isupper():
                keys.append(("shift", c.lower()))
            elif c.isascii() and (c.islower() or c.isdigit()):
                keys.append((c,))
            else:
                raise ValueError(f"cannot type character {c!r}")
        for names in keys:
            self.key(*names)

    def click(self, x, y):
        """Click at a place given as fractions of the screen."""
        def ev(t, **d):
            return {"type": t, "data": d}
        self.command("input-send-event", events=[ev("abs", axis="x", value=int(x * 32767)), ev("abs", axis="y", value=int(y * 32767))])
        time.sleep(0.1 * SLOW)
        for down in (True, False):
            self.command("input-send-event", events=[ev("btn", button="left", down=down)])
            time.sleep(0.05 * SLOW)

    def screenshot(self, name):
        path = self.dir / f"{name}.png"
        try:
            self.command("screendump", filename=str(path), format="png")
        except Failure:  # QEMU before 7.1
            self.command("screendump", filename=str(path.with_suffix(".ppm")))
            path = path.with_suffix(".ppm")
        time.sleep(0.5)
        self.log(f"{self.name}: screenshot {path}")
        return path

    def _screen(self, name):
        """Read QEMU's binary PPM. The header length depends on the current video mode."""
        path = self.dir / f"{name}.ppm"
        try:
            self.command("screendump", filename=str(path))
            with path.open("rb") as f:
                if f.readline(16) != b"P6\n":
                    raise Failure(f"{self.name}: invalid screendump format")
                size = re.fullmatch(rb"([0-9]+) ([0-9]+)\n", f.readline(64))
                if not size or f.readline(16) != b"255\n":
                    raise Failure(f"{self.name}: invalid screendump header")
                w, h = map(int, size.groups())
                pixels = f.read()
                if not w or not h or len(pixels) != w * h * 3:
                    raise Failure(f"{self.name}: incomplete screendump for {w}x{h}")
                return w, h, pixels
        finally:
            path.unlink(missing_ok=True)

    def colors(self, name):
        """Number of different colours on the screen: a text console has few."""
        _, _, px = self._screen(name)
        return self._sampled_colors(px)

    @staticmethod
    def _sampled_colors(px):
        return len({px[i:i + 3] for i in range(0, len(px), 3 * 97)})

    def _text_console_frame(self):
        """A visible, low-palette VT: check contrast and splash on one frame."""
        frame = self._screen("console-probe")
        _, _, px = frame
        # Even a low-palette splash or boot-loader logo is not a console.
        if self._splash_frame(*frame):
            return None
        palette = {}
        for i in range(0, len(px), 3):
            color = px[i:i + 3]
            palette[color] = palette.get(color, 0) + 1
            # Linux's virtual console uses at most 16 colours; the graphical
            # splash has many more. Stop scanning as soon as it cannot be a VT.
            if len(palette) > 16:
                return None
        background = max(palette, key=palette.get)
        # Require visible foreground strokes, not a blank frame or a stray
        # pixel. A real monochrome console may only have two colours.
        contrast = sum(n for color, n in palette.items()
                       if max(abs(a - b) for a, b in zip(color, background)) >= 64)
        return frame if contrast >= 16 else None

    def is_text_console(self):
        return self._text_console_frame() is not None

    def wait_text_console(self, name, timeout):
        end = time.monotonic() + timeout * SLOW
        while time.monotonic() < end:
            if self.proc.poll() is not None:
                raise Failure(f"{self.name}: the machine ended waiting for the text console")
            frame = self._text_console_frame()
            if frame is not None:
                # Save the frame which met the visual predicate, not a second
                # screendump that might show a different state.
                w, h, px = frame
                path = self.dir / f"{name}.ppm"
                with path.open("wb") as f:
                    f.write(f"P6\n{w} {h}\n255\n".encode("ascii"))
                    f.write(px)
                self.log(f"{self.name}: screenshot {path}")
                return path
            time.sleep(1)
        self.screenshot(name + "-timeout")
        raise Failure(f"{self.name}: the text console did not come back")

    @staticmethod
    def _splash_frame(w, h, px):
        """The logo of the boot menu or splash, on an already captured frame."""
        for y in (h * 105 // 800, h * 268 // 800):
            offset = (y * w + w // 2) * 3
            r, g, b = px[offset:offset + 3]
            if r > 200 and 100 < g < 170 and b < 100:
                return True
        return False

    def is_splash(self):
        """The logo of the boot menu or the splash: orange, in the middle, at a known height."""
        return self._splash_frame(*self._screen("splash-probe"))

    def accent_at(self, x, y):
        """Is there something in the accent colour of the desktop at this place of the 1280x800 screen?"""
        w, h, px = self._screen("accent-probe")
        offset = ((y + 14) * h // 800 * w + x * w // 1280) * 3
        r, g, b = px[offset:offset + 3]
        return r > 190 and 80 < g < 150 and b < 70

    def picture_ready(self, at_least=200, skip_splash=False):
        # Apply both predicates to the same capture: a splash may disappear
        # before a second probe, without the expected picture being ready.
        w, h, px = self._screen("probe")
        return self._sampled_colors(px) >= at_least and not (
            skip_splash and self._splash_frame(w, h, px))

    def wait_picture(self, name, timeout, at_least=200, skip_splash=False):
        end = time.monotonic() + timeout * SLOW
        while time.monotonic() < end:
            if self.proc.poll() is not None:
                raise Failure(f"{self.name}: the machine ended while waiting for {name}")
            if self.picture_ready(at_least, skip_splash):
                return self.screenshot(name)
            time.sleep(1)
        self.screenshot(name + "-timeout")
        raise Failure(f"{self.name}: no graphical screen ({name})")

    # --- serial console ---

    def _read(self, wait):
        r, _, _ = select.select([self.ser], [], [], wait)
        if not r:
            return False
        try:
            d = self.ser.recv(65536)
        except OSError:
            d = b""
        if not d:
            return None
        self.serial_log.write(d)
        self.serial_log.flush()
        self.buf += d.decode(errors="replace")
        return True

    def expect(self, pattern, timeout=60, fail=None):
        """Wait for a regular expression; returns the match and drops the text before its end."""
        end = time.time() + timeout * SLOW
        while True:
            clean = re.sub(r"\x1b(\[[0-9;?]*[A-Za-z]|\][^\a]*\a|[()][A-Z0-9])|\r", "", self.buf)
            m = re.search(pattern, clean, re.M)
            if m:
                self.buf = clean[m.end():]
                return m
            bad = re.search(fail or r"Kernel panic|end Kernel|This is the rescue shell", clean)
            if bad:
                raise Failure(f"{self.name}: saw \"{bad[0]}\"\n{clean[-1500:]}")
            left = end - time.time()
            if left <= 0:
                raise Failure(f"{self.name}: no /{pattern}/ in {timeout * SLOW:.0f} s; last output:\n{clean[-1500:]}")
            if self._read(min(left, 1)) is None or self.proc.poll() is not None:
                while self._read(0.2):
                    pass
                clean = self.buf.replace("\r", "")
                if re.search(pattern, clean, re.M):
                    continue
                raise Failure(f"{self.name}: the machine ended while waiting for /{pattern}/; last output:\n{clean[-1500:]}")

    def send(self, text):
        self.ser.sendall(text.encode())

    def prepare_shell(self):
        """Make the prompt recognizable."""
        self.send("\n export PS1='@@''> ' PAGER=cat; stty -echo cols 200; bind 'set enable-bracketed-paste off'\n")
        self.expect(r"@@> ", 60)
        time.sleep(0.5)
        while self._read(0.3):
            pass
        self.buf = ""

    def run(self, cmd, timeout=60, check=True):
        """Run a command in the shell on the serial line; returns its output."""
        self.buf = ""
        self.send(cmd + "\necho \"@rc=$?@\"\n")
        m = self.expect(r"(?s)\A(.*?)@rc=(\d+)@\n", timeout)
        out = m[1].replace("@@> ", "").strip("\n")
        if check and m[2] != "0":
            raise Failure(f"{self.name}: \"{cmd}\" failed ({m[2]}):\n{out[-1500:]}")
        return out

    def shutdown_complete(self):
        """Guest poweroff and reboot under -no-reboot should exit QEMU normally."""
        status = self.proc.poll()
        if status is None:
            return False
        while self._read(0.1):
            pass
        if status:
            reason = f"signal {-status}" if status < 0 else f"status {status}"
            raise Failure(f"{self.name}: qemu exited with {reason} during shutdown: {self._qemu_err()}")
        return True

    def wait_off(self, timeout=60):
        end = time.time() + timeout * SLOW
        while time.time() < end:
            self._read(0.2)
            if self.shutdown_complete():
                return
        self.screenshot("not-off")
        raise Failure(f"{self.name}: the machine did not turn off; last output:\n{self.buf[-1000:]}")
