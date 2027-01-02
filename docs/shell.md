# The Andesite desktop: design

The desktop is part of the operating system, not a set of separate programs on
top of it. Three rules make it so:

1. **One system service.** `andesited` (root) is the only way the desktop changes
   the system: network, packages, updates, users, time, power, disks, services.
   The command line tools and the desktop see the same state, live. Bluetooth is
   the exception: Settings scans and pairs devices through BlueZ directly.
2. **One shell.** `andesite-shell` (per user) draws everything around the
   windows: taskbar, Start, search, quick settings, notifications, calendar,
   on-screen displays, lock screen, permission prompts, power menu, wallpaper.
3. **One look, one settings store.** All apps use GTK 4 with libadwaita and
   `libandesite`. A change in Settings (dark mode, accent, text size, wallpaper,
   keyboard, night light...) applies to every part at once, without a restart.

```
 boot splash -> greeter -> session
                             |
   labwc (compositor: floating windows, snapping, title bars, workspaces)
     |-- andesite-shell     org.andesite.Shell1 on the session bus
     |-- Settings, Files, Software, Terminal, Editor, Monitor, ...
              |  libandesite (proxies, permission flow, style)
              v
        andesited           org.andesite.System1 on the system bus
              |-- quarry (packages)   |-- iwd, dhcpcd (network)
              |-- dinit (services)    |-- shadow (users)
              |-- sysfs (power, backlight), udev (disks), chrony (time)
```

## What the user sees

* From power button to desktop without console text: GRUB theme, splash,
  greeter, session share background and logo. Escape shows the text.
* First start: a setup assistant (language, keyboard, network, time zone,
  account, look), the same pages as in Settings. The live system offers "Try" and
  "Install", and the installer is graphical.
* Taskbar at the bottom: Start, pinned and running apps with window previews or
  lists, icons of programs that go on without a window (`tray.c`), tray area (network, volume, battery), clock, notification count, show-desktop corner.
* Or, in Settings → Look → Desktop, choose **Menu bar and dock**: a menu bar at
  the top, a dock, a full-screen app launcher and window buttons on the left.
  Ordinary app windows can still float, snap or maximize. `taskbar.c` draws the
  bottom bar in both styles, `status.c` the icons and the clock for either,
  `menubar.c` the rest. Panels ask `andesite_is_dock_style()` where to open;
  `lib/style.c` and `data/style/dock.css` change the apps, `session-config.c` the
  compositor.
* Start (Super): pinned apps, all apps, one search for apps, settings pages,
  files, a calculator, and software that is not installed yet, with an install button.
  Right click on an app: pin, app info, uninstall.
* Quick settings (Super+A): Wi-Fi, Ethernet, dark mode, night light, do not
  disturb and power saver switches; volume and choice of sound output or input;
  brightness; battery; lock; power; and a link to Settings.
* Notifications with actions, history (Super+N) and do not disturb. Updates,
  low battery, new USB drives and finished screenshots arrive as notifications with
  buttons that do the obvious thing.
* Snapping by drag and with Super+arrows, Alt+Tab, Super+D, Super+E files, Super+I settings,
  Super+L lock, Print and Super+Shift+S screenshots, Ctrl+Shift+Esc monitor.
* A permission prompt, drawn by the shell above everything with the keyboard
  grabbed. Apps never see the password.
* Opening a `.qpk` file opens Software. An unknown command in the terminal names
  the package that has it. Links and files open in the default app, which is set in
  Settings.

## Choose or recover the desktop layout

Super+I opens Settings in either style. Under **Look → Desktop**, choose
**Taskbar** or **Menu bar and dock**. The pinned apps on the bottom bar
are shared between the styles. Under **Taskbar and dock**, you can change
icon alignment in taskbar mode, or icon size and magnification in dock mode.

In dock mode, Super or the **All apps** button on the dock opens the launcher
across the screen. The magnifying glass on the menu bar opens search on its
own. Super+Space does the same when there is only one keyboard layout; with
multiple layouts it switches between them.

If your bottom bar is hidden, move the pointer to the bottom edge. If the
focused window is full-screen, Super+F leaves full-screen mode. If you still
cannot reach the layout controls, try Super+T to open a terminal. From there,
or from a text login as the same desktop user, run:

```sh
GSETTINGS_BACKEND=keyfile gsettings reset org.andesite.desktop desktop-style
GSETTINGS_BACKEND=keyfile gsettings reset org.andesite.desktop taskbar-autohide
```

Do not use `doas`: these are per-user settings. This restores the default
Taskbar and disables auto-hide without resetting your other preferences.
If needed, save your work and log out and back in.

If the desktop does not start, the `text` boot option gives you a text login
(see [services.md](services.md#how-the-system-starts)). The session's log is
`~/.local/state/andesite/session.log` (or `$XDG_STATE_HOME/andesite/session.log`
when set); the previous session's log has an extra `.old` suffix.

## Permissions

Reading state is free for local users. Changing system-wide state needs membership
of `wheel` and a recent password check, except for these:

* Wi-Fi connections, power mode, brightness, power off, reboot and suspend do not
  need it.
* Any user may mount a removable drive; only the user who mounted it (or an
  unlocked administrator) may unmount or eject it.
* People may change their own password (by entering the old one), full name and
  picture.

1. An app calls a method; `andesited` answers `org.andesite.Error.AuthRequired`.
2. `libandesite` calls `org.andesite.Shell1.Authenticate(its system bus name, reason)`.
3. The shell shows the prompt and calls `Auth.UnlockFor(app's bus name, admin user, password)`.
4. `andesited` checks the password against shadow, slows down repeated failures,
   and allows that one connection privileged calls for five minutes. `libandesite` retries.

`andesited` runs commands with an argument vector, never through a shell, and validates
every name it is given. On the live system `wheel` needs no password.

### Programs that need the administrator

Programs made for other systems start themselves with polkit's `pkexec` when they need root.
Andesite has no polkit. Its `pkexec` (`src/shell/shell/pkexec.c`) has no rights and passes only
the program's name to `Programs.Start`; `andesited` then starts the program itself, after the
same password prompt. It does so only if all of this is true:

* The program is in the list in `daemon/programs.c`. Today that is GParted. Another one is
  added there after somebody has looked at what it does as root.
* It and the packages of the other distribution that it needs came from the signed archive,
  not from a downloaded file.
* Its file belongs to root, and nobody else can write to it.

The program gets a connection to the compositor and nothing else of the caller's: no arguments,
no variables, no session bus. For programs that know only X11, `pkexec` lets root into the user's
Xwayland, and the program gets its number. It can therefore not show settings such as the dark style. It is a
program that runs as root on the user's desktop, as on other systems: while it is open, another
program of the same user could press its buttons, and through the X server have it load a module
(the setting `Gtk/Modules`), which is as good as being root. So programs that only read or change
the user's own files do not belong in the list.

## Settings store

GSettings with the keyfile backend (`GSETTINGS_BACKEND=keyfile`), schema
`org.andesite.desktop` in `src/shell/data`. The shell mirrors color scheme, accent
(where the schema has `accent-color`), fonts, text scale, cursor, animations and
button layout to the GNOME schemas (`org.gnome.desktop.interface`,
`org.gnome.desktop.wm.preferences`), enables screen-reader support in
`org.gnome.desktop.a11y.applications`, and regenerates the compositor and terminal
configuration when needed.

## Source

One meson project, `src/shell`, C11, GTK >= 4.14, libadwaita >= 1.5 (so that it also builds on a
common development machine and in CI). Interfaces are in `src/shell/data/dbus`; code is
generated from them with `gdbus-codegen`.

| Directory      | Program | Owner |
|----------------|---------|-------|
| `data/`        | D-Bus interfaces, schema, style, icons, .desktop files | lead (icons: desktop) |
| `lib/`         | `libandesite` | lead |
| `settings/`    | Settings | lead |
| `daemon/`      | `andesited` | pkg |
| `software/`    | Software (store and updates) | pkg |
| `shell/`       | `andesite-shell`, `andesite-session` | desktop |
| `greeter/`     | `andesite-greeter`, splash | boot |
| `setup/`       | first-start assistant, graphical installer | boot |
| `files/`       | Files | toolchain |
| `apps/`        | Text Editor, System Monitor, Image Viewer, Calculator | toolchain |

App IDs are `org.andesite.<Name>`. Every subdirectory has its own `meson.build`, included from the top
one when it exists, so that nobody's unfinished work breaks another's build.

## Test the desktop on a development host

From the repository root, configure a separate build directory. This leaves
the desktop running on the host alone.

```sh
meson setup build/desktop src/shell -Ddaemon=false --werror --wrap-mode=nodownload
meson compile -C build/desktop
meson test -C build/desktop --print-errorlogs
```

For a smaller build, add `-Dparts=apps,browser` to the setup command. The apps
need GtkSourceView 5.10 or later. SQLite enables the browser storage tests.
WebKitGTK 6.0 and SQLite together enable the browser itself. The address bar
tests need neither. The full shell also needs Wayland, its protocols and
GTK4 Layer Shell. See the [desktop CI job](../.github/workflows/check.yml)
for a working Ubuntu setup.

With `xvfb-run`, `xauth` and `dbus-run-session` installed at setup time, Meson
also runs the tests that need a display: Text Editor, Image Viewer, Calculator,
Start search and the setup pages. Each gets a temporary home, session bus and
display. Run one on its own with, for example,
`meson test -C build/desktop editor --print-errorlogs`. These tests do not
require root or an Andesite image.

### Run the uninstalled desktop

From the repository root, run a program with the mock system service and
an invisible Wayland display. The runner uses the programs and launchers
in the build and source trees, private D-Bus buses and a temporary home.
It needs labwc, GLib tools, dbus-daemon and Python with PyGObject. Install
grim to capture screenshots and wlr-randr to change the display size.

```sh
tests/mock/run -s build/settings.png build/desktop andesite-settings
MOCK_LIVE=1 tests/mock/run build/desktop tests/mock/smoke build/screens
```

The second command opens Start, Quick Settings, Files, Settings, Software
and the graphical installer, checks that they respond and saves six PNGs.
It stops at the installer's first page. Try `MOCK_NO_WIFI=1` or
`MOCK_NO_BATTERY=1` to see the desktop without those devices. Set
`MOCK_HOME` to a dedicated test directory to keep settings between runs.
