# The desktop

The package `desktop` installs a complete graphical session: the sway
compositor, the foot terminal, a launcher, notifications, a bar, a lock screen,
sound, fonts, a file manager, an image viewer and a small web browser. It is
Wayland only; there is no X server.

    quarry install desktop

## Starting it

Log in on a text console as a normal user and run

    start-desktop

The live image does this by itself. To have an installed system start the
desktop after a login on the first console, create the marker file:

    touch /etc/andesite/desktop-autostart

The user must be a member of the groups `seat`, `video`, `input` and `audio`,
and the service `seatd` must run (it is enabled when the package is installed).

If something goes wrong, `start-desktop` prints the end of its log. The whole
log is in `~/.local/state/andesite/desktop.log`.

## Keys

Super is the key with the Windows or Command logo. `Super+/` shows every
binding in a searchable list. The ones to know first:

| Keys | Action |
|------|--------|
| Super+Enter | Terminal |
| Super+D or Super+Space | Application launcher |
| Super+E, Super+B | File manager, web browser |
| Super+Q | Close window |
| Super+arrows, or H J K L | Move focus; with Shift, move the window; with Ctrl, resize it |
| Super+1 ... 9 | Workspace; with Shift, move the window there |
| Super+F, Super+Shift+Space | Full screen, float |
| Super+left button, right button | Move or resize a window with the mouse |
| Print, Shift+Print, Super+Print | Screenshot of the screen, a region, the window |
| Super+Esc | Lock |
| Super+Shift+E | Log out, restart, power off |

Screenshots go to `~/Pictures` and to the clipboard.

The bar reacts to the mouse: click the volume to mute it and scroll on it to
change it, click the processor or memory load for a system monitor, the date for
a calendar, the network for addresses and the power symbol for the session menu.

## Changing it

System-wide defaults are ordinary configuration files that `quarry` leaves alone
once you have edited them. Copies in your home directory take precedence:

| Program | System | Yours |
|---------|--------|-------|
| sway and the bar | `/etc/sway/config` | `~/.config/sway/config` |
| foot | `/etc/xdg/foot/foot.ini` | `~/.config/foot/foot.ini` |
| launcher | `/etc/xdg/fuzzel/fuzzel.ini` | `~/.config/fuzzel/fuzzel.ini` |
| notifications | `/etc/andesite/mako.conf` | `~/.config/mako/config` |
| lock screen | `/etc/swaylock/config` | `~/.config/swaylock/config` |

For small additions there is no need to copy the sway configuration. Files in
`~/.config/sway/config.d/` ending in `.conf` are read after it:

    # ~/.config/sway/config.d/local.conf
    input type:keyboard xkb_layout de
    output eDP-1 scale 1.5
    output * bg ~/Pictures/photo.png fill

Reload with Super+Shift+C.

## Graphics cards

sway draws with the processor (the `pixman` renderer) when there is no usable
GPU, for example in a virtual machine or with the boot-time frame buffer. This
is what `start-desktop` picks when `/dev/dri/renderD128` does not exist. To force
it, set `WLR_RENDERER=pixman` before starting. In virtual machines the mouse
cursor is drawn by software too; `WLR_NO_HARDWARE_CURSORS=0` turns that off.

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

The wallpaper, the dimmed picture of the lock screen and boot menu, and the
cursor theme are drawn by two small programs in `packages/andesite-artwork`:
`columns.c` and `cursors.c`. The logo is `docs/logo/andesite.svg`.

| Colour | Value |   | Colour | Value |
|--------|-------|---|--------|-------|
| background | `#14171c` | | ember (accent) | `#f0883e` |
| surface | `#1c2027` | | red | `#e5646e` |
| line | `#2c333f` | | green | `#8fbf7f` |
| text | `#d5dbe5` | | yellow | `#e6c26a` |
| muted text | `#8893a6` | | blue | `#7aa8d8` |
