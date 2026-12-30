# Accessibility

**A screen reader does not run on Andesite yet**, so the desktop cannot be used
without seeing it. Its own programs are ready for one: every control has a
name and a role, and what happens away from the focus is announced. What is
missing is below.

What helps today is in Settings: text size, pointer size and animations under
Look, dark and light, and a zoom level per site in the browser.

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
`--tree` prints what is read. It cannot tell whether a name is a good one, and
it does not open dialogs or the lock screen.

## What is missing for speech

[Orca](https://orca.gnome.org) is the screen reader for GTK programs. Version 50
needs the following, and none of it is packaged yet unless noted:

| Part | Why |
|------|-----|
| at-spi2-core | the accessibility bus itself; without it GTK programs offer nothing. Built with introspection for Orca |
| gobject-introspection, pygobject | Orca is written in Python and reaches these libraries through them. glib, pango, harfbuzz, gdk-pixbuf, graphene and gstreamer have to be built again with introspection, which their recipes turn off |
| GTK 3 with ATK, pycairo | Orca's settings and what it draws |
| speech-dispatcher with dotconf and libsndfile, espeak-ng | the voice |
| dasbus, setproctitle, python-xdg | Python modules (Python itself is packaged) |
| liblouis, brltty | only for braille |

**The compositor** is the other half. On Wayland a program sees only the keys
meant for it, and Orca needs its own from everywhere. It asks for them over D-Bus,
through `org.freedesktop.a11y.Manager`. GNOME's Mutter answers there. labwc
and wlroots do not, so Orca would read the focus aloud but not take commands.
labwc needs a patch for this, or a small service of ours that uses a protocol
labwc would have to add.

A sensible order:

1. at-spi2-core, started on demand from the session bus. The test above can
   then run on Andesite itself.
2. espeak-ng and speech-dispatcher, checked with `spd-say`.
3. Introspection, pygobject, GTK 3 and Orca, with a switch in Settings, a
   shortcut, and a way to start it on the login screen and in the installer.
   That is where someone who cannot see the screen starts.
4. The keys in labwc.
