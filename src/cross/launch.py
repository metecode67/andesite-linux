"""Run native x86-64 programs in the desktop session, without changing mounts."""
from contextlib import contextmanager
import os
from pathlib import Path

ARCH = "x86_64-linux-gnu"
LOADER = "ld-linux-x86-64.so.2"
DISTROS = ("debian", "ubuntu")


def data_home():
    folder = Path(os.getenv("XDG_DATA_HOME") or Path.home() / ".local/share")
    if not folder.is_absolute() or any(c in str(folder) for c in ":;$\n"):
        raise ValueError("Unsafe data directory for the dynamic loader")
    return folder


def directory(distro):
    if distro not in DISTROS:
        raise ValueError("Unknown distribution")
    return data_home() / "andesite-cross" / distro


def store_for(distro):
    from store import Store
    return Store(directory(distro))


def environment(root, distro, binary):
    env = os.environ.copy()
    usr = root / "usr"
    lib = usr / "lib" / ARCH
    env["ANDESITE_CROSS"] = distro
    env["PATH"] = env.get("PATH", "/usr/bin:/bin") + ":" + str(usr / "bin")
    env["XDG_DATA_DIRS"] = env.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share") + ":" + str(usr / "share")
    env.setdefault("SSL_CERT_FILE", "/etc/ssl/certs/ca-certificates.crt")
    env.setdefault("GIT_SSL_CAINFO", env["SSL_CERT_FILE"])
    env.setdefault("FONTCONFIG_FILE", "/etc/fonts/fonts.conf")
    for key, path in {
        "GIT_EXEC_PATH": usr / "lib/git-core",
        "GIT_TEMPLATE_DIR": usr / "share/git-core/templates",
        "LIBGL_DRIVERS_PATH": lib / "dri",
        "__EGL_VENDOR_LIBRARY_DIRS": usr / "share/glvnd/egl_vendor.d",
        "VK_DRIVER_FILES": usr / "share/vulkan/icd.d",
        "VLC_PLUGIN_PATH": lib / "vlc/plugins",
        "GIO_EXTRA_MODULES": lib / "gio/modules",
        "LOCPATH": usr / "lib/locale",
        "XLOCALEDIR": usr / "share/X11/locale",
        "XKB_CONFIG_ROOT": usr / "share/X11/xkb",
        "GIMP3_DATADIR": usr / "share/gimp/3.0",
        "GIMP3_PLUGINDIR": lib / "gimp/3.0",
        "GIMP3_SYSCONFDIR": root / "etc/gimp/3.0",
    }.items():
        if path.is_dir():
            env[key] = str(path)
    qt = [str(lib / v / "plugins") for v in ("qt6", "qt5") if (lib / v / "plugins").is_dir()]
    if qt:
        env["QT_PLUGIN_PATH"] = ":".join(qt)
        if env.get("WAYLAND_DISPLAY"):
            env.setdefault("QT_QPA_PLATFORM", "wayland")
    if binary.name == "soffice.bin":
        program = binary.parent
        env.update(URE_BOOTSTRAP=f"vnd.sun.star.pathname:{program}/fundamentalrc",
                   BRAND_BASE_DIR=program.parent.as_uri(), UNO_PATH=str(program))
    return env


def command(root, binary, argv, appdir=None):
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise ValueError(f"Missing executable {binary}")
    with binary.open("rb") as file:
        magic = file.read(20)
    if magic.startswith(b"#!"):
        return [str(binary), *argv[1:]]
    if not magic.startswith(b"\x7fELF\x02\x01") or magic[18:20] != b"\x3e\x00":
        raise ValueError("Expected an x86-64 ELF or script")
    lib = root / "usr/lib" / ARCH
    loader = lib / LOADER
    if not loader.is_file():
        raise ValueError("Install the Debian runtime from Software first")
    paths = [lib, lib / "pulseaudio", root / "usr/lib", root / "lib" / ARCH, root / "lib"]
    if binary.name == "soffice.bin":
        paths.insert(0, binary.parent)
    appdir = appdir or os.environ.get("APPDIR")
    if appdir:
        paths[:0] = [Path(appdir) / "usr/lib" / ARCH, Path(appdir) / "usr/lib"]
    if any(any(c in str(p) for c in ":;$\n") or not p.is_absolute() for p in paths):
        raise ValueError("Unsafe library path")
    return [str(loader), "--inhibit-cache", "--library-path", ":".join(map(str, paths)),
            "--argv0", argv[0], str(binary), *argv[1:]]


def x11_only(binary):
    # Inspect the executable's needed library names without running it.
    with binary.open("rb") as file:
        data = file.read(65536)
    return (b"libX11.so." in data or b"libXt.so." in data or b"libxcb.so." in data) and not any(
        b in data for b in (b"libwayland", b"libgtk-", b"libQt", b"libgdk-", b"libSDL"))


@contextmanager
def xserver(root, env):
    import secrets
    import select
    import struct
    import subprocess
    import tempfile
    binary = root / "usr/bin/Xwayland"
    if not binary.is_file():
        raise ValueError("Install xwayland from the same distribution in Software")
    with tempfile.TemporaryDirectory() as work:
        auth = Path(work) / "auth"
        # FamilyWild with an empty display number matches the dynamically assigned display.
        record = bytearray(b"\xff\xff")
        for value in (b"", b"", b"MIT-MAGIC-COOKIE-1", secrets.token_bytes(16)):
            record += struct.pack(">H", len(value)) + value
        auth.write_bytes(record)
        env["XAUTHORITY"] = str(auth)
        read, write = os.pipe()
        try:
            args = ["Xwayland", "-nolisten", "tcp", "-auth", str(auth), "-displayfd", str(write),
                    "-terminate", "-geometry", "1280x800"]
            process = subprocess.Popen(command(root, binary, args), env=env, pass_fds=(write,))
        except Exception:
            os.close(read)
            raise
        finally:
            os.close(write)
        try:
            if not select.select([read], [], [], 10)[0]:
                raise TimeoutError("Xwayland did not start")
            display = os.read(read, 32).strip()
            if not display.isdigit():
                raise ValueError("Xwayland could not open a display")
            env["DISPLAY"] = ":" + display.decode("ascii")
            yield
        finally:
            os.close(read)
            if process.poll() is None:
                process.terminate()
            process.wait()


def launch(distro, binary, argv, use_x11=False):
    if os.geteuid() == 0:
        raise PermissionError("Run as the desktop user")
    root = directory(distro) / "current/files"
    if binary.name in ("libreoffice", "soffice") and binary.is_relative_to(root):
        binary = root / "usr/lib/libreoffice/program/soffice.bin"
        argv = [str(binary), f"-env:BRAND_BASE_DIR={binary.parent.parent.as_uri()}",
                f"-env:INIFILENAME=vnd.sun.star.pathname:{binary.parent}/sofficerc", *argv[1:]]
    env = environment(root, distro, binary)
    if (binary.name == "soffice.bin" and env.get("WAYLAND_DISPLAY")
            and not any(arg in ("--headless", "--convert-to", "--cat", "--print-to-file")
                        for arg in argv[1:])):
        env.setdefault("SAL_USE_VCLPLUGIN", "gtk3")
    args = command(root, binary, argv)
    if (not env.get("DISPLAY") and env.get("WAYLAND_DISPLAY") and binary.name != "Xwayland"
            and (use_x11 or (args[0] != str(binary) and x11_only(binary)))):
        import subprocess
        with xserver(root, env):
            return subprocess.call(args, env=env)
    os.execve(args[0], args, env)
