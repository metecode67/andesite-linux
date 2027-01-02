"""The newest desktop on a virtual graphics card with 3D, and programs from Debian and for Windows that use it."""
import base64, functools, http.server, io, os, subprocess, sys, threading, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests/boot"))
from vm import VM, SLOW  # noqa: E402
iso, repo, out, gl, want = sys.argv[1], sys.argv[2], Path(sys.argv[3]), sys.argv[4] == "gl", sys.argv[5:]
www = out / "www"; www.mkdir(parents=True)
class H(http.server.SimpleHTTPRequestHandler):
    def translate_path(s, p):
        n = os.path.basename(p); return str(www / n) if (www / n).exists() else os.path.join(repo, n)
    def do_PUT(s):
        (www / os.path.basename(s.path)).write_bytes(s.rfile.read(int(s.headers["Content-Length"]))); s.send_response(200); s.end_headers()
    def log_message(s, *a): pass
srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H); threading.Thread(target=srv.serve_forever, daemon=True).start()
bits = out / "bits"
subprocess.run(["xorriso", "-osirrox", "on", "-indev", iso, "-extract", "/boot", bits], check=True, capture_output=True)
label = subprocess.run(["blkid", "-o", "value", "-s", "LABEL", iso], capture_output=True, text=True).stdout.strip()
extra = ["-kernel", bits / "vmlinuz", "-initrd", bits / "initramfs.img", "-append", f"live=LABEL={label} console=tty0 console=ttyS0,115200 loglevel=4"]
if gl: extra += ["-device", "virtio-vga-gl,xres=1280,yres=800", "-display", "sdl,gl=on"]
for f in (out / "files").glob("*") if (out / "files").exists() else []: (www / f.name).write_bytes(f.read_bytes())
with VM(out, "gl", iso=iso, memory=9000, cpus=4, vga="none" if gl else "virtio", extra=extra, log=print) as vm:
    vm.expect(r"live@andesite-live", 120); vm.prepare_shell(); time.sleep(8)
    def sh(c, t=60):
        try: r = vm.run(c, t, False)
        except Exception as x: r = f"!! {x}"[:1500]
        print(f"\n$ {c[:300]}\n{r}", flush=True)
    sh(f"H=http://10.0.2.2:{srv.server_port}; export XDG_RUNTIME_DIR=/run/user/1000; eval $(tr '\\0' '\\n' </proc/$(pidof -s andesite-shell)/environ | grep -E '^(DISPLAY|WAYLAND_DISPLAY|DBUS_SESSION_BUS_ADDRESS|WLR_[A-Z_]*|GSK_RENDERER|LIBGL_[A-Z_]*|GDK_BACKEND|QT_QPA_PLATFORM|SDL_VIDEODRIVER|XDG_CURRENT_DESKTOP|XDG_SESSION_TYPE)=' | sed \"s/=\\(.*\\)/='\\1'/;s/^/export /;s/$/;/\")")
    vm.run("shot() { grim -t jpeg -q 60 /tmp/$1.jpg && curl -s -T /tmp/$1.jpg $H/; }; pkill andesite-welcom", 30, False)
    sh("env | grep -E 'DISPLAY|WLR|GSK|LIBGL'; /usr/lib/andesite/gpu-check; echo gpu-check $?; cat /proc/uptime; grep -oE '/usr/lib/(libgallium|libGLES)[^ ]*' /proc/$(pidof -s labwc)/maps | sort -u")
    vm.run(f"doas rm -f /etc/quarry.d/0-medium.repo; printf 'url = http://10.0.2.2:{srv.server_port}\\nsignature = optional\\n' | doas tee /etc/quarry.d/andesite.repo >/dev/null; doas quarry sync", 120, False)
    for line in (Path(__file__).parent / (want[0] if want else "gl.txt")).read_text().splitlines():
        if not line.strip() or line.startswith("#"): continue
        t, _, c = line.partition(" "); sh(c, int(t))
    sh("free -m | head -2; doas dmesg | tail -5; grep -iE 'error|fail' ~/.local/state/andesite/session.log | grep -v RTKit | tail -8")
from PIL import Image
for f in sorted(www.glob("*.jpg")):
    b = io.BytesIO(); Image.open(f).convert("RGB").resize((800, 500)).save(b, "JPEG", quality=55); d = base64.b64encode(b.getvalue()).decode()
    for i in range(0, len(d), 4000): print("SHOT", f.stem, d[i:i + 4000])
