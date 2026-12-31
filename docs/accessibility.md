# Accessibility

**Super+Alt+S turns the screen reader on and off**, in the desktop, on the login
and lock screens, in the first-start assistant and in the live system, where the
installer is. The reader is [Orca](https://orca.gnome.org), and its voice is
eSpeak NG, in the language of the system. There is also a switch in Settings, under
Look. What the installer was used with stays on in the installed system: at its login
screen and for the first user.

Orca's own commands start with Insert: with H to try out keys, with T for the time,
with S to be silent, with Space for its preferences. On a keyboard without that key,
open the preferences with Super+R and `orca --setup` and choose the laptop layout, in
which Caps Lock takes its place.

In Settings, under Look, there are also text size, pointer size and animations, and
the browser remembers a zoom level per site.

What does not work yet:

* The terminal (foot) tells a screen reader nothing about its text.
* While the screen is locked, Orca reads the fields but takes no commands, because it
  would otherwise hear, and could say, the password that is typed there.
* There is no braille output, and no reading of mathematics.
* Nothing speaks before the login screen: not the boot menu, not the question for the
  passphrase of an encrypted disk, and not the text consoles.

## What the programs do

GTK offers what is on the screen on the accessibility bus (AT-SPI). It knows
the role and state of its widgets, but not always what they are for. When you
change `src/shell`:

* Give a name to an entry (its placeholder does not count), a list row and a
  toggle or button without a plain label: `andesite_label()`. A tooltip is
  enough for a button that shows only an icon.
* Use `andesite_option_new()` for a button that is one of several choices, such
  as an accent colour. A style that only looks chosen says nothing.
* Announce what appears away from the focus with `andesite_say()`: an error
  under a password field, the next page of the installer, a notification.
* A window needs a title even when none is shown.

`tests/accessibility/run BUILD` checks this. It opens the programs, the pages of
Settings and both setup flows, the login screen and the panels of the shell on
an invisible display and reads them as a screen reader does. It fails for
anything that can be operated and has no name. `-k TEXT` picks screens and
`--tree` prints what is read. It cannot tell whether a name is a good one; it
exercises the network address dialog but does not cover the lock screen or
every dialog.

The part `reader` of the same test checks when `andesite-session` starts and stops
the screen reader, with stand-ins for Orca and PipeWire; it also exercises the
login-screen path of the session. The boot test `screen_reader` presses the keys
in the live system and listens to its sound card. The boot test `first_start`
turns the screen reader on in the first-start assistant and checks that the
setting and the Orca process are there for the new user after installation and
again after a disk-only reboot.

## How speech works

| Part | What it does |
|------|--------------|
| at-spi2-core | The accessibility bus. GTK and the web engine put what is on the screen there; it starts with the first program that asks for it |
| orca | Reads that bus and decides what to say. Written in Python; its preferences are a GTK 3 window |
| python-gobject, python-cairo, python-dasbus | How Orca reaches the libraries below |
| gobject-introspection, gobject-typelibs | Descriptions of the libraries, from which python-gobject makes Python modules |
| speech-dispatcher, espeak-ng, sonic | The voice, played through PipeWire |

`andesite-session` runs Orca while the setting `screen-reader` is on and starts it
again if it crashes. When Orca ends by itself without an error, because it was told to quit, the setting goes off. On the
login screen, `andesite-session greeter` does the same with the settings of the user
`greeter`, and starts PipeWire there only for this.

**The keys.** On Wayland a program sees only the keys that are for it, but Orca needs
its commands from everywhere. It asks the compositor over D-Bus, through
`org.freedesktop.a11y.Manager`, as GNOME's Mutter offers it. labwc has a patch for this
in `packages/labwc`. In a user's session the name
is on the bus only while the screen reader is on; the login screen's compositor offers it
all the time, because its configuration is a fixed file. It answers only the
program that has Orca's own name, and it passes nothing on while the screen is locked. Orca looks for it once, when it starts, so the session waits for it.

**Introspection.** The recipes of glib, harfbuzz, pango and gdk-pixbuf turn
introspection off, so that the base system does not need Python to be built.
`gobject-typelibs` builds these four once more and keeps only the descriptions. It has to
have the same versions; its build stops with a message when it does not.
