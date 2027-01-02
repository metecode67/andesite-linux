# The desktop

The package `desktop` installs the Andesite desktop: floating windows (the
compositor labwc), one shell for everything around them, and apps that share its
look, settings and permissions. It runs on Wayland. The compositor supports
Xwayland for X11 applications, but the X server is not part of the default
installation; it comes separately with [optional programs from other
distributions](foreign.md) that need it.
How the parts work together is described in [shell.md](shell.md).

The installer's *desktop* profile already includes the graphical login. If you
installed a text-mode system, the standard text image alone does not contain
the desktop packages.

If your text installation has only a root account, first create a regular
login account with a password and membership in the desktop device groups
`video`, `audio`, `render` and `seat`, as the installer does. The graphical
login does not offer root as a user; installing the greeter later does not
start the first-start account assistant.

With a [repository](quarry.md#repositories) that supplies the desktop packages,
install the desktop **with a graphical login** as an administrator (omit `doas`
if already logged in as root):

```sh
doas quarry install desktop andesite-greeter
```

The `andesite-greeter` package enables the login screen for the next boot.
Save your work and reboot without the `text` kernel option to use it.

If you prefer to keep a text login, install just `desktop`. After rebooting,
log in on a local text console and run `andesite-session` as your regular user,
not with `doas`. Its log is `~/.local/state/andesite/session.log` by default.

## Two styles

The first-start assistant and the graphical installer ask for it, and **Settings > Look > Desktop**
switches between them at any time, with everything open:

* **Taskbar** (the default): one bar at the bottom with Start, the apps, status
  and clock. Window buttons are on the right.
* **Menu bar and dock**, for people who are used to a Mac: a menu bar at the top
  with the system menu, the app in front and its windows, search, status and
  clock; a dock with the apps and the trash; all apps on the whole screen; and
  round window buttons on the left. It has greys and a wallpaper of its own.

Dark mode, the accent and everything else in Settings work the same in both.
**Settings > Taskbar and dock** has icon alignment in the taskbar style, hiding
in both styles, size and magnification for the dock, the battery percentage, the
clock format and the number of workspaces.

An app keeps its own menus in its window: the menu bar has what can be done with
any app, such as hiding or quitting it. `gsettings set org.andesite.desktop
desktop-style dock` (or `taskbar`) does the same as Settings.

## Keys

Super is the key with the Windows or Command logo.

| Keys | Action |
|------|--------|
| Super | Start: type to find apps, settings, files, software, or to calculate |
| Super+A, Super+N | Quick settings, notifications and calendar |
| Super+E, Super+I, Super+B, Super+T | Files, Settings, browser, terminal |
| Super+Return, Ctrl+Alt+T | Terminal |
| Super+R, Alt+F2 | Run a command |
| Alt+F1 | Start |
| Alt+Tab, Super+Tab | Next window; Alt+Shift+Tab selects the previous one |
| Alt+Space | Open the window menu (minimize, maximize, change workspace or close) |
| Super+Left, Right | Snap to half the screen; with Shift, move to the next display |
| Super+Shift+Up, Down | Snap to the top or bottom half |
| Super+Up | Toggle maximize |
| Super+Down | Minimize the window |
| Super+D | Show the desktop |
| Super+Ctrl+Left, Right | Previous or next workspace; with Shift, take the window along |
| Super+1 ... 9 | Go to an existing workspace (four by default); with Shift, send the window there without switching to it |
| Super+Space | Switch keyboard layouts when more than one is configured |
| Super+F | Toggle full screen |
| Alt+F4, Super+Q | Close the window |
| Super+left button, right button | Move or resize a window with the mouse |
| Print, Super+Shift+S (or Shift+Print), Alt+Print | Screenshot of the screen, an area, the window |
| Ctrl+Shift+Esc | System monitor |
| Super+L | Lock the screen |
| Ctrl+Alt+Delete, Super+Shift+E | Power menu |
| Super+Alt+S | Turn the [screen reader](accessibility.md) on or off, also on the login and lock screens |

With the dock there are also:

| Keys | Action |
|------|--------|
| Super | All apps |
| Super+Space | Open the search field when only one keyboard layout is set |
| Super+W | Close the window |
| Super+M, Super+H | Minimize the window |
| Super+comma | Settings |

Screenshots go to `~/Pictures/Screenshots` and to the clipboard.

## Calculate in Start

Press Super and type an expression. Select the result to copy it. Start and
Calculator use the same arithmetic, including relative percentages
(`200 + 10%` gives `220`), powers (`2^3`), factorials (`5!`) and binary or
hexadecimal numbers (`0b101`, `0xff`). Start uses degrees, like Calculator
when it opens. Use Calculator for radians or to reuse the last answer with
`ans`.

Start waits for closing parentheses and ignores a number on its own, so
searching for a year still finds files. Prefix a number with `=` to show it
as a calculation.

## Settings

The Settings app changes everything at once: shell, apps, title bars, terminal.
The values are in `~/.config/glib-2.0/settings/keyfile`. The configuration of
labwc and foot is generated from them in `$XDG_RUNTIME_DIR/andesite`; your own
`~/.config/foot/foot.ini` is used instead when it exists.

## Text Editor

When another program changes an open file, **Reload** reads the new version
from disk. If you have edits, the editor asks before replacing them. Cancel
to keep working, or use Ctrl+Shift+S to save a separate copy. A failed reload
leaves the open document and its undo history in place.

### Comparing responsiveness

Compare two Andesite builds on **each** computer, old or new, before comparing
results across machines. Record the release/ISO or source commit, live or
installed session, CPU, GPU, RAM, storage type, display resolution and refresh
rate, desktop style, AC or battery power, and the Power mode in Settings (if
shown). Keep these and the workload the same for both runs. Do not change
renderer or CPU policy settings, disable security features or thermal limits,
or compare a VM with a physical computer as if they were the same hardware.
Power mode, when shown, requests a firmware or CPU energy preference; it does
not specify a fixed clock speed.

These are interactive tests, not GPU utilization or frame-latency measurements.
System Monitor shows total CPU usage and bars for logical CPUs (processor
hardware threads), not individual application threads. One busy logical CPU
can be a bottleneck without a high total. Low idle CPU usage is normal.

Use a non-personal test file. This creates a new private temporary directory
and a repeatable 100,000-line, 3.4 MB text file before timing anything:

```sh
bench=$(mktemp -d) &&
    LC_ALL=C awk 'BEGIN {
        for (i=1; i<=100000; i++) printf "Andesite desktop test line %06d\n", i
    }' > "$bench/lines.txt" &&
    printf '%s\n' "$bench/lines.txt"
```

1. After a fresh login and creating the fixture, close other apps and allow two
   minutes to settle. Open System Monitor (Ctrl+Shift+Esc), select Resources
   and observe Processor and Memory for one minute. Record typical values
   and the highest samples you see (not continuous peak measurements), plus
   swap use, CPU speed and temperature when shown. Keep Resources visible
   during both sets of timed trials, or close it for both to avoid its own
   sampling work or if screen space is limited (report only idle resource
   readings then).
2. Open Text Editor and use Open to choose the printed path. Time from the Open
   confirmation to the document being displayed and responsive. Keep the first
   open after login separate; close the document and repeat five times for warm
   runs. Report the median and slowest of those five, and any visible stalls.
3. Repeat the five warm runs with a non-sensitive local video playing in the
   native media player (mpv). Use a clip long enough to cover each trial and
   restart it before the next one. Keep the same clip, window size and player
   options. Switch between editor and player with Alt+Tab ten times after each
   open; note visible pauses, playback interruptions, and resource readings
   if the monitor is visible.
   Compare the warm loaded results with the warm results without playback.
   Skip this part if you have no comparable local clip.

Use the same timing method (a stopwatch is enough for delays large enough to
measure with it). Report the actual elapsed times, not estimated frame rates.
Repeat after a fresh login to account for variation, and stop if there are
overheating symptoms or hardware warnings. Report actual results,
including failures, in a
[hardware report](https://github.com/metecode67/andesite-linux/issues/new?template=hardware-report.md).
Do not include personal files or unreviewed logs.

## Web browser

Web Browser (`andesite-browser`) is built on WebKitGTK. Web pages run in
separate processes inside a bubblewrap sandbox. It blocks known advertising and
tracking hosts (the list is `src/shell/browser/filters.json`); the lock in the
address bar shows the certificate and has the choices for a single site. WebRTC
calls and protected (DRM) video do not work, and a video inside a page that was opened from the
disk stays empty (open the video itself, with the media player). Dillo is a much smaller browser
without scripts.

Press Ctrl+Shift+P to open a private window. Its address bar suggests
bookmarks without drawing on regular browsing history. Private windows
share cookies and a download list until the last private window closes.
Downloaded files and bookmarks remain on disk. The browser omits private
downloads from Recent Files and leaves their names out of notifications.

To start with a fresh window, turn off **Open the last tabs again** in
Preferences. This also removes the saved list of regular tabs. Use the
History window to clear past visits separately.

## The tiling session

`quarry install desktop-tiling` adds a second session, "Andesite Tiling", with
the compositor sway. `Super+/` lists its keys. It has its own configuration in
`/etc/sway/config`.

## Graphics cards

The desktop draws with the processor (the `pixman` renderer) when there is no usable
GPU, for example in a virtual machine or with the boot-time frame buffer. This
is what `andesite-session` picks when `/usr/lib/andesite/gpu-check` finds no card
that really draws. To force
it, set `WLR_RENDERER=pixman` before starting. In virtual machines the mouse
cursor is drawn by software too; `WLR_NO_HARDWARE_CURSORS=0` turns that off.

Mesa has the OpenGL drivers for Intel (iris, crocus, i915), AMD (radeonsi, r600,
r300), NVIDIA (nouveau) and virtual cards (virgl, svga), and llvmpipe, which
draws on the processor. The optional `eglinfo` from `mesa-demos` reports rendering
for its own EGL test contexts, not the compositor's renderer. Programs that use
Vulkan pull in `vulkan-loader` and with it `mesa-vulkan`
(Intel, AMD, virtual cards and the processor; there is no Vulkan for NVIDIA).

### Video

The graphics card decodes H.264, HEVC, VP9 and the other formats it knows, through
VA-API. That leaves the processor free, which decides on a small laptop whether
a video plays smoothly. Web pages use it (GStreamer's `va` elements), and so does mpv:
`/etc/mpv/mpv.conf` sets `hwdec=auto-safe`, and your own `~/.config/mpv/mpv.conf`
overrides it. What the card cannot decode, the processor does, and with most of NVIDIA's
cards that is everything.

| Graphics card | Package with the driver |
|---------------|-------------------------|
| Intel since 2014 (Broadwell and later) | `intel-media-driver` |
| Intel from 2010 to 2014 | `intel-vaapi-driver` |
| AMD | `mesa` |

The live system has both Intel drivers, and the installer puts them on a computer
with Intel graphics. On a system installed before that was so, or after changing
the graphics card: `doas quarry install intel-media-driver intel-vaapi-driver`.

### Checking graphics performance

A working picture alone does not tell whether a GPU is doing the drawing. From
a terminal in the desktop session, as your normal user, run:

```sh
timeout 15s /usr/lib/andesite/gpu-check
printf 'GPU probe exit: %s\n' "$?"
```

A probe exit of 0 means that at least one render node made a usable OpenGL ES
context without a recognized software renderer. Exit 1 means the probe did not
find one; 124 means it timed out. Other failures are worth noting, too.

If the optional `mesa-demos` package is already installed, run in the same session:

```sh
timeout 15s eglinfo -B -p wayland
printf 'EGL probe exit: %s\n' "$?"
```

This requests the Wayland platform rather than probing other platforms and
devices as well. In brief mode (`-B`), record the actual `Wayland platform:`
section, its EGL vendor/version and any OpenGL or OpenGL ES `renderer:` lines;
the EGL driver name is not printed in this mode. Exit 0 alone is not proof:
the platform may be unsupported (no Wayland section), a default display may be
tried instead, or EGL may initialize without a usable GL context. Record
timeouts (124), errors or missing Wayland renderer lines as inconclusive.

Names such as llvmpipe indicate CPU rendering for the context reported. Neither a
render node nor a successful probe establishes the compositor's or an application's
renderer, GPU utilization, frame time or which GPU a program will choose on a
computer with more than one. A QEMU boot using virtual graphics or the safe,
non-accelerated menu entry checks the fallback, not physical GPU performance.

If the optional `vulkan-tools` package is already installed, run
`timeout 15s vulkaninfo --summary` as your normal user in the active desktop
session. Note each device's `deviceName`, `deviceType`, `apiVersion` and driver
name/version where reported, not the device or driver UUIDs. A
`PHYSICAL_DEVICE_TYPE_CPU` device, such as Mesa's lavapipe, uses the processor.
An enumerated hardware device does not establish which GPU an application uses
or whether it can present frames. A failed or timed-out Vulkan query does not
rule out working OpenGL acceleration. For performance, record the application's
own selected device and frame times; do not force a device just for the report.

If the optional `vainfo` package is already installed, run
`timeout 15s vainfo --display wayland` as your normal user in the active
desktop session. It reports the initialized VA-API driver's version and
advertised video profiles and entrypoints. `vainfo` is a diagnostic, not a
driver; these capabilities do not prove that mpv uses them. A failed or
timed-out query describes this session's display/driver path, not every
capability of the GPU. Record the result without forcing a driver or changing
permissions.

For video, mpv is already included in the desktop. If you have a local,
non-sensitive video clip at least one minute long, compare software decoding
with automatically selected hardware decoding. Use Bash in the terminal:

```sh
clip='/path/to/your/local-video.mp4'
for mode in no auto; do
    printf '\nRequested decoder: %s\n' "$mode"
    time mpv --no-config --hwdec="$mode" --framedrop=vo --length=60 \
        --term-status-msg='hwdec=${hwdec-current} output-drops=${frame-drop-count}' \
        "$clip"
done
```

The status line reports the decoder actually in use (`no` is software) and
frames dropped by mpv's video output. Note the final counters and the user and
system CPU times printed by Bash. The requested hardware mode may fall back
to software: support depends on the actual GPU, driver and video codec, not
just OpenGL acceleration. This comparison measures playback, not the peak
throughput or power consumption of the entire computer.

Run the same clip at the same window size or full-screen resolution at least
three times per mode; alternate which mode goes first, keeping the power mode,
display refresh rate, background work and cooling conditions as similar as
possible. Compare the typical CPU time and dropped frames, not just a single
run. A useful desktop should have low idle work and use available resources when
a workload needs them; constant 100% CPU or GPU use is not itself a speed goal.

In a hardware report, include the ISO or commit, CPU/GPU, memory, live or
installed session, renderer, display mode, and video codec/resolution if tested.
Mark acceleration separately from basic display success. By default the live
system does not include the dedicated NVIDIA firmware in its running filesystem
(the installer can use it if available in the medium's repository), so results can differ
after installation. Do not install or change firmware just for a report. Do not
include private paths, video data or unredacted logs.

## Sound

PipeWire and WirePlumber run inside the session. `wpctl status` lists devices,
`wpctl set-default ID` selects one, `alsamixer` shows the hardware controls. The
service `alsa` restores the hardware levels at boot.

## Fonts

`andesite-fonts` brings Inter (interface), JetBrains Mono (terminal), WenQuanYi
Micro Hei (Chinese, Japanese, Korean), Noto Color Emoji and a symbol font for
icons, and sets them as defaults in `/etc/fonts/conf.d/50-andesite.conf`. Put
your own fonts in `~/.local/share/fonts`.

## Artwork

The wallpapers, the dimmed picture of the lock screen and boot menu, the title bar
buttons and the cursor theme are drawn by small programs in `packages/andesite-artwork`:
`columns.c`, `dunes.c`, `buttons.c` and `cursors.c`. App icons come from
`src/shell/data/icons/generate.py`. The logo is `docs/logo/andesite.svg`.

| Colour | Value |   | Colour | Value |
|--------|-------|---|--------|-------|
| background | `#14171c` | | ember (accent) | `#f0883e` |
| surface | `#1c2027` | | red | `#e5646e` |
| line | `#2c333f` | | green | `#8fbf7f` |
| text | `#d5dbe5` | | yellow | `#e6c26a` |
| muted text | `#8893a6` | | blue | `#7aa8d8` |
