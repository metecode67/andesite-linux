# Accessibility

**Super+Alt+S turns the screen reader on and off**, in the desktop, on the login
and lock screens, in the first-start assistant and in the live desktop, where the
graphical installer is. The reader is [Orca](https://orca.gnome.org), and its
voice is eSpeak NG, in the language of the system. There is also a switch in
Settings, under Look; it is shown when Orca is installed. With the desktop
profile, the installer's choice is kept in the installed system: at its login
screen and for the first user. The graphical installer takes the setting of the
live session; the text installer reads `SCREEN_READER=yes` from its answer file.

Orca's own commands start with Insert: with H to try out keys, with T for the
time, with S to turn speech off or on, and with Space for its preferences. On a
keyboard without that key, open the preferences with Super+R and `orca --setup`
and choose the laptop layout, in which Caps Lock takes its place.

In Settings, under Look, there are also text size, pointer size, animations and
transparent bars, and the browser remembers a zoom level per site.

What does not work yet:

* The terminal (foot) tells a screen reader nothing about its text.
* While the screen is locked, Orca reads the fields but takes no commands, because it
  would otherwise hear, and could say, the password that is typed there.
* There is no braille output, and no reading of mathematics.
* Andesite's own programs are in English only. The voice uses the language of the
  system, but the labels it reads are English.
* Nothing speaks before the login screen: not the boot menu, not the question for the
  passphrase of an encrypted disk, and not the text consoles.

## What the programs do

GTK offers what is on the screen on the accessibility bus (AT-SPI). It knows
the role and state of its widgets, but not always what they are for. When you
change `src/shell`:

* Give a name to an entry (its placeholder does not count), a list row and a
  toggle or button without a plain label: `andesite_label()`. A tooltip is the
  fallback name for a button that shows only an icon.
* Use `andesite_option_new()` for a button that is one of several choices, such
  as an accent colour. A style that only looks chosen says nothing.
* Use `andesite_describe()` for a longer explanation that should be read after the
  name, such as the state behind a quick-settings tile or the subtitle of a row.
* Announce what appears away from the focus with `andesite_say()`: an error
  under a password field, the next page of the installer, a notification.
* A window needs a title even when none is shown.

`sudo tests/accessibility/run BUILD` checks this on a headless compositor.
It runs a private system service and connects as two test users. If the host
lacks either user, the test needs permission to create a mount namespace and
uses a temporary copy of `/etc/passwd` inside it. It starts
Calculator, Image Viewer, System Monitor, Text Editor, Files, Settings, Software,
the Web Browser, the live welcome window, both setup flows, the login screen, and
the shell in both desktop styles, then reads each screen as a screen reader does.
It also checks announcements for notifications, on-screen displays (including
fast volume-key repeats), page changes and search results, presses Apply in the
Settings network-address dialog, checks the screenshot area chooser, and
exercises the `reader` part described below. It fails for anything operable, or
taking the keyboard, without a name. `-k TEXT` picks screens and `--tree` prints
what is read. It cannot tell whether a name is a good one. It opens the Settings
network-address dialog to press Apply, but it does not check other dialogs or the
lock screen.

The `reader` part checks when `andesite-session` starts and stops Orca, using
stand-ins for Orca, PipeWire and WirePlumber. It checks that Orca waits for the
compositor's key service, restarts after a crash, stays on when WirePlumber
exits, turns the setting off after a clean exit, ends when it hangs, and that
`andesite-session screen-reader` reports a missing `orca`. The boot test
`screen_reader` presses Super+Alt+S in the live system and checks that Orca runs
and that the recorded sound card output is not silent. The boot test
`first_start` turns the reader on in the assistant and checks after a disk-only
reboot that the new user has `screen-reader=true` and Orca running.

## How speech works

| Part | What it does |
|------|--------------|
| at-spi2-core | The accessibility bus. GTK and the web engine put what is on the screen there; it starts with the first program that asks for it. `andesite-session` copies `screen-reader` to `org.gnome.desktop.a11y.applications screen-reader-enabled`, which makes the web engine and others describe their content |
| orca | Reads that bus and decides what to say. Written in Python; its preferences are a GTK 3 window |
| gtk3 | Orca's preferences and other GTK 3 programs. A patch starts the ATK bridge in the Wayland-only build; without it GTK 3 windows are silent |
| python-gobject, python-cairo, python-dasbus | Python bindings for GLib, GTK and Cairo, and the D-Bus library Orca uses |
| gobject-introspection, gobject-typelibs | `gobject-introspection` is the build-time scanner; `gobject-typelibs` ships the generated descriptions that `python-gobject` loads and the `libharfbuzz-gobject` library they need. Its `.gir` sources are in `gobject-girs` |
| speech-dispatcher, dotconf, libsndfile, espeak-ng, sonic | The voice: Speech Dispatcher drives the eSpeak NG module and plays it through PipeWire |

`andesite-session` runs Orca while the setting `screen-reader` is on and starts it
again with a growing delay after a crash. When Orca exits cleanly, as when it is
quit from its own menu, the setting goes off. Stopping Orca sends SIGTERM and
kills it after five seconds if it has not ended. On the login screen,
`andesite-session greeter` does the same with the settings of the user `greeter`;
PipeWire is started there only while the screen reader is wanted, and stays for
the life of the login screen.

**The keys.** On Wayland a program sees only the keys that are for it, but Orca needs
its commands from everywhere. It asks the compositor over D-Bus for
`org.freedesktop.a11y.KeyboardMonitor`, which listens on the bus name
`org.freedesktop.a11y.Manager` as GNOME's Mutter does. labwc has a patch for this
in `packages/labwc`. The compositor owns the name only while its configuration has
`<keyboard><screenReader>yes</screenReader>`. In a user's session
`andesite-session` writes that from the setting and reconfigures labwc when it
changes, so the name is present only while the screen reader is on. The login
screen's configuration is a fixed file that always sets it. The compositor answers
only the owner of Orca's own bus name, `org.gnome.Orca.KeyboardMonitor`, and sends
no key events while the screen is locked. Orca looks for the manager once when it
starts, so `andesite-session` waits, up to about 30 seconds and also for
PipeWire's socket, before starting it.

**Introspection.** The recipes of glib, harfbuzz, pango and gdk-pixbuf turn
introspection off, so those libraries do not depend on Python or the introspection
tools at run time. `gobject-typelibs` builds these four once more in a private
tree and installs the generated descriptions and the `libharfbuzz-gobject`
library they need; the `.gir` sources are in its `gobject-girs` subpackage. It
has to have the same versions as the four recipes and stops with a message when
one differs.
