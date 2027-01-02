"""Chooses the packages that a program needs. Andesite does for some of them itself."""
import re

from versions import I386, NAME, ONLY64, accepts, dependencies

# What Andesite provides, and the package that has it, if that may not be installed. Two copies of
# these would fight over the same files and the same job, or they make no sense without systemd.
NATIVE = dict.fromkeys("""
adduser apparmor apt base-files base-passwd bash bsdutils bubblewrap ca-certificates coreutils cron cron-daemon-common dash dbus dbus-bin
dbus-daemon dbus-session-bus-common dbus-system-bus-common dbus-user-session dbus-x11 default-dbus-session-bus default-dbus-system-bus
dbus-session-bus dbus-system-bus debconf debconf-2.0 debianutils desktop-file-utils diffutils dmsetup dpkg e2fsprogs findutils
fontconfig fontconfig-config grep gtk-update-icon-cache gzip hicolor-icon-theme adwaita-icon-theme hostname init init-system-helpers
initscripts install-info kmod login login.defs logrotate logsave lsb-base mount ncurses-base ncurses-bin passwd pipewire pipewire-alsa
pipewire-bin pipewire-pulse pkexec policykit-1 polkitd pulseaudio pulseaudio-utils rtkit sed sensible-utils shared-mime-info systemd
systemd-sysv systemd-timesyncd systemd-resolved systemd-cryptsetup sysvinit-core sysvinit-utils tar tzdata ucf udev util-linux
uuid-runtime wireplumber xdg-desktop-portal xdg-user-dirs xkb-data libpam-modules libpam-modules-bin libpam-runtime libpam-systemd
default-logind logind dconf-cli
""".split()) | {"fontconfig": "fontconfig", "fontconfig-config": "fontconfig",
               "shared-mime-info": "shared-mime-info",
               "hicolor-icon-theme": "hicolor-icon-theme",
               "adwaita-icon-theme": "adwaita-icon-theme",
               "desktop-file-utils": "desktop-file-utils",
               "xdg-user-dirs": "xdg-user-dirs",
               "openssl": "openssl", "procps": "procps-ng", "psmisc": "psmisc", "gawk": "gawk", "mawk": "gawk", "iproute2": "iproute2"}

# Programs find these through a file in another package, or only say that they would be nice to have
ALSO = {
    "libc6": ("libc-bin",),
    "libqt6gui6": ("qt6-wayland", "qt6-gtk-platformtheme"),
    "libqt5gui5t64": ("qtwayland5", "qt5-gtk-platformtheme"),
    "libegl1": ("libegl-mesa0", "libgl1-mesa-dri"),
    "libgl1": ("libgl1-mesa-dri",),
    "libx11-6": ("xwayland",),  # it may be all that the program can do
    "xwayland": ("libegl1",),  # without it the server ends at once
    "libvulkan1": ("mesa-vulkan-drivers",),
    "libgtk-3-0t64": ("librsvg2-common",),
    "libgtk-4-1": ("librsvg2-common",),
    "libreoffice-core": ("libreoffice-gtk3",),
    "texlive-latex-recommended": ("texlive-pictures", "texlive-fonts-recommended"),
    **dict.fromkeys(("texstudio", "texmaker", "kile", "gummi", "lyx"), ("texlive-latex-recommended",)),
    "wine": (I386 + "wine32",),  # most Windows programs still are, or bring, a 32-bit one
}
# The same, but only beside the package in the middle: a tool like ffmpeg would bring the whole of X11 with the drivers
BESIDE = (("libva2", "libgl1-mesa-dri", "va-driver-all"),)  # without one the processor decodes every video


def backends(name):
    """Menu entries whose executable is in one of several other packages."""
    name = name.removeprefix(I386)
    if name == "doublecmd-common":
        # The menu and /usr/bin/doublecmd link are in common; the target is
        # in one of the recommended, mutually exclusive GTK/Qt backends.
        return ("doublecmd-gtk", "doublecmd-qt")
    if name.startswith("lazarus-ide-") and (m := re.fullmatch(r"lazarus-ide-(\d+(?:\.\d+)+)", name)):
        # The versioned common IDE has the menu and startlazarus, but not
        # the IDE binary (made available by a widgetset package).
        return (f"lazarus-ide-gtk2-{m[1]}", f"lazarus-ide-qt5-{m[1]}")
    return ()


# Downloaded .deb files still ask for these. Later releases have renamed them, or nothing is lost without them
RENAMED = {"libgdk-pixbuf2.0-0": "libgdk-pixbuf-2.0-0", "libappindicator1": "libayatana-appindicator1", "libappindicator3-1": "libayatana-appindicator3-1",
           "gconf2": None, "gconf-service": None, "libgconf-2-4": None, "libgconf2-4": None, "kde-cli-tools": None, "kde-runtime": None, "trash-cli": None, "gvfs-bin": None}
ONCE = ("xwayland", "libc-bin")  # programs, which serve the 32-bit ones as well

# A name that needs the list of 32-bit packages, besides those that begin with i386-
WIDE = ("wine", "runtime32")

# "debian-runtime" is for programs that come from elsewhere: AppImages and downloads
RUNTIME = """libc6 libc-bin libstdc++6 libgcc-s1 zlib1g libgtk-3-0t64 libgl1 libegl1 libgles2 libopengl0 libglx0 libgbm1 libdrm2 libvulkan1
libnss3 libnspr4 libasound2t64 libpulse0 libfontconfig1 libfreetype6 libdbus-1-3 libx11-6 libx11-xcb1 libxcb1 libxkbcommon0 libxkbcommon-x11-0
libxss1 libxtst6 libxrandr2 libxinerama1 libxcursor1 libxi6 libxft2 libsm6 libice6 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1
libxcb-render-util0 libxcb-xinerama0 libxcb-shape0 libwayland-client0 libwayland-cursor0 libwayland-egl1 libcups2t64 libsecret-1-0 libnotify4
libatspi2.0-0t64 libusb-1.0-0 libudev1 libfuse2t64 libgmp10 libgpg-error0 libharfbuzz0b libfribidi0 libjack-jackd2-0 libp11-kit0 libcurl4t64
libbz2-1.0 libexpat1 libuuid1 libcom-err2 libkeyutils1 librsvg2-common""".split()


class Unavailable(ValueError):
    wide = False  # whether the list of 32-bit packages may have it


def resolve(catalogue, wanted, title="the distribution", also=()):
    """Returns ({name: record}, {name: [names it needs]}, {native packages needed})."""
    chosen, needs, native = {}, {}, {}

    def variant(name, by):
        """The package that serves `by`: a 32-bit one needs 32-bit libraries, unless it says otherwise."""
        if name.endswith(ONLY64):
            return name.removesuffix(ONLY64)
        if not by.startswith(I386) or name.startswith(I386):
            return name
        rec = catalogue.get(name)
        return name if rec is not None and rec["shared"] or name in ONCE else I386 + name

    later = []  # choices wait: something else may settle them
    queue = []
    pending_backends = []  # let all declared dependencies pick a backend first

    def pick(choice, by):
        for name, op, version in choice:
            name = variant(name, by)
            if name in chosen and accepts(chosen[name]["version"], op, version):
                return name
        for name, op, version in choice:
            plain = name.removesuffix(ONLY64).removeprefix(I386)
            if plain in NATIVE:
                if NATIVE[plain]:
                    native.setdefault(by, set()).add(NATIVE[plain])
                return None
            name = variant(name, by)
            rec = catalogue.get(name)
            if rec is None or not accepts(rec["version"], op, version):
                rec = catalogue.provider(name, op, version)
            if rec is not None:
                provider = rec["name"].removeprefix(I386)
                if provider in NATIVE:
                    if NATIVE[provider]:
                        native.setdefault(by, set()).add(NATIVE[provider])
                    return None
                take(rec)
                return rec["name"]
        for name, _, _ in choice:
            if name in RENAMED:
                rec = catalogue.get(variant(RENAMED[name], by)) if RENAMED[name] else None
                if rec is not None:
                    take(rec)
                if rec is not None or RENAMED[name] is None:
                    return rec and rec["name"]
        text = " | ".join(f"{n} ({o} {v})" if o else n for n, o, v in choice) or "a package for another kind of computer"
        problem = Unavailable(f"{by} needs {text}, which {title} does not have")
        problem.wide = any(name.startswith(I386) for name, _, _ in choice)
        raise problem

    def take(rec):
        name = rec["name"]
        if name in chosen:
            return
        chosen[name], needs[name] = rec, []
        for group in dependencies(rec["predepends"]) + dependencies(rec["depends"]):
            (later if len(group) > 1 else queue).append((name, group))
        for extra in ALSO.get(name.removeprefix(I386), ()) + (tuple(also) if name == "libc6" else ()):
            extra = variant(extra, name)
            if catalogue.get(extra) is not None:
                queue.append((name, [(extra, None, None)]))
        if names := backends(name):
            pending_backends.append((name, names))

    for name in dict.fromkeys(wanted):
        if not re.fullmatch(NAME, name):
            raise Unavailable(f"'{name}' is not the name of a package")
        if name.removeprefix(I386) in NATIVE:
            raise Unavailable(f"Andesite has {name.removeprefix(I386)} itself")
        rec = catalogue.get(name)
        if rec is None:
            rec = catalogue.provider(name, None, None)
        if rec is None:
            raise Unavailable(f"{title} has no package {name}")
        take(rec)
        # Some menu entries are in a package of their own, and the program is in the one that needs it
        base = catalogue.get(re.sub("-(common|data)$", "", rec["name"]))
        if base is not None and base["name"] != rec["name"] and base["name"] not in NATIVE and catalogue.has_app(rec["name"]):
            take(base)
            needs[rec["name"]].append(base["name"])
    while queue or later or pending_backends:
        if queue or later:
            by, group = queue.pop() if queue else later.pop(0)
        else:
            by, names = pending_backends.pop(0)
            options = [variant(n, by) for n in names]
            # Double Commander's common package is shared. An already chosen
            # 32-bit backend can serve it, but do not introduce 32-bit
            # programs just to get a menu entry.
            if by == "doublecmd-common":
                options += [I386 + n for n in names if I386 + n in chosen]
            group = []
            for n in options:
                rec = chosen.get(n)
                if rec is None:
                    rec = catalogue.get(n)
                # A backend has to depend on this very common package. In
                # particular, skip one from a different source version if
                # its dependency pins a different common package version.
                if rec is not None and any(
                    variant(dep, n) == by and accepts(chosen[by]["version"], op, ver)
                    for deps in dependencies(rec["predepends"]) + dependencies(rec["depends"])
                    for dep, op, ver in deps
                ):
                    group.append((n, None, None))
            if not group:
                raise Unavailable(f"{by} needs a matching backend ({' | '.join(options)}), which {title} does not have")
        got = pick(group, by)
        if got and got != by and got not in needs[by]:
            needs[by].append(got)
        if not queue and not later:
            for name, beside, extra in ((i386 + n, i386 + b, i386 + e) for i386 in ("", I386) for n, b, e in BESIDE):
                if name in chosen and beside in chosen and extra not in chosen and catalogue.get(extra) is not None:
                    queue.append((name, [(extra, None, None)]))
    return chosen, needs, native
