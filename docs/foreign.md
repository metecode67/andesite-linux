# Programs from other distributions

Andesite is built with the C library musl. Most Linux programs that can be downloaded are built
for glibc, and expect libraries in places where Andesite has none. This page describes how they
run on Andesite all the same: directly, as ordinary programs, without a container, an emulator or
a second system beside this one.

The desktop comes with the package that does this, `quarry-debian`, but with no program or list
from Debian. A system that does not use it runs no extra process and downloads nothing: the daily
check for updates leaves it out until there is a list ([What it costs](#what-it-costs)). Who does
not want it can remove it in Software or with `doas quarry remove quarry-debian`.

## Using it

* **Software** gets the list of Debian's programs when it is first open. They are then in the
  categories and in the search, marked *Debian*. They are installed, updated and removed like all
  others, and open from Start. On the live system, where the list would fill the memory, it comes with
  *Load List*. Where the package is missing, as on an older installation, *Turn On* in the same place
  installs it.
* **A `.deb` file** opens in Software, which shows what it is and what else it needs.
* **An AppImage** opens in Software the first time, with a warning that nobody has checked it.
  *Add to Start* unpacks it. From then on a double click on the file starts it at once.
* **Another downloaded program** may run when its required libraries are available:
  `doas quarry install debian-runtime` installs common ones, and `debian-runtime32` those for a
  32-bit program. Software offers them when its check reports them missing; it is not a
  guarantee that every program will work.
* **A Windows program** (`.exe`, `.msi`) opens with Wine, or shows Wine's page in Software when it
  is not installed.

From a normal user's terminal, install and refresh the optional catalogue. Commands that
change system packages use `doas quarry`; the catalogue search and info commands do not:

```sh
doas quarry install quarry-debian   # only where it is not here already
doas quarry sync                    # gets the list
quarry-debian search paint          # look through Debian's packages
quarry-debian info debian-gimp      # what it is, and what else it needs
doas quarry install debian-gimp
```

`quarry-debian search` looks in the saved foreign catalogue, whereas ordinary
`quarry search` searches Quarry's package indexes (including foreign packages
already prepared for Quarry). The foreign search excludes names in Andesite's
native-package mapping (which does not always name a native package) and their
32-bit-prefixed variants, then shows up to 60 matching names. If a broad search
misses a program, narrow the search or ask for its exact package name with
`quarry-debian info debian-NAME`. Also try ordinary `quarry search` for a
native equivalent.

Read any `Problem:` line from `quarry-debian info` before installing. For
example, a missing dependency can be reported together with `Packages: 0`
and a successful command exit status. The displayed package count, download
and disk sizes estimate selected foreign packages that need preparing, using
catalogue metadata (plus a supplied local file, with no download counted for
that file). They include installed foreign packages whose selected version is
newer and can be recognized as an update by Quarry. If the version comparison
returns no usable result, Debian-newer versions are counted conservatively.
The figures exclude native dependencies and count whole package sizes, not
the difference in disk use or only downloads not already cached. Before the
optional 32-bit catalogue is available, info for a local 32-bit package or one
that needs a 32-bit dependency may count only the named package. An empty
`Problem:` field does not establish that its dependencies are available.
These figures are not an install-plan preview, an exact free-space requirement
or a compatibility test.

For a downloaded `.deb` file from a source you trust, inspect its information first.
This does not authenticate the local file. Install it only if you want it:

```sh
quarry-debian info ./downloaded.deb
doas quarry install ./downloaded.deb
```

If a trusted publisher supplies an application and a separate companion `.deb`
that it needs, give both files to Quarry in the same install transaction:

```sh
doas quarry install ./application.deb ./companion.deb
```

The importer can match a dependency to a supplied file's simple `Provides`
declaration. An unversioned alias does not satisfy a versioned dependency;
a declared provided version must meet the requirement. Quarry records
the concrete package dependency, not an alias for future transactions.
`quarry-debian info` examines one file at a time and may report a missing
companion that was not supplied to that query. There is no `quarry --dry-run` preview of these helper
packages. Check every file's source; neither multi-file import nor dependency
resolution authenticates a local file or guarantees that the program runs.

To add a trusted AppImage from the command line, install its common runtime first.
Unlike Software's guided installation, `andesite-appimage add` does not install that
runtime for you. Run the add command as your normal user, not with `doas`:

```sh
doas quarry install debian-runtime
andesite-appimage add Joplin.AppImage
```

AppImages added to Start are managed for your own account, not in Quarry's
system package database. Their installed pages in Software have **Update** and
**Remove** buttons. From your regular user's terminal, list the AppImages you
have added:

```sh
andesite-appimage list
```

Replace `ID` in the following commands with the exact ID before the colon in
the list. `andesite-appimage info appimage-ID` shows its details;
`andesite-appimage check ID` can contact the update source, and
`andesite-appimage update ID` replaces the unpacked copy if a different
matching release asset is found and its digest and application ID checks
succeed. These commands do not need `doas`. The updater currently supports
embedded GitHub Releases (`gh-releases-zsync`) update information with a
matching asset and its SHA-256 digest. Checking that digest is not publisher
authentication.
If an update is unavailable this way, you can obtain a newer file from a
publisher you trust and open it in Software; **Replace the One in Start**
appears when its application ID matches one already added.

Removing from the installed page (or using `andesite-appimage remove ID`)
removes the unpacked copy and its Start entry. It does not remove a separate original
download, your files and settings outside that copy, or the system-wide
`debian-runtime` package.

The daily check for updates, when enabled, and `doas quarry sync` refresh
repository indexes. Sync also downloads and prepares newer versions of installed
catalogue packages; native package archives are fetched as needed during upgrade,
not during index refresh. Available updates appear on the *Updates* page; the
daily check can also install them automatically if automatic installation is
enabled. `doas quarry upgrade` updates native and catalogue packages, not your
per-user AppImages; an imported local `.deb` does not acquire a trusted vendor
update source just by being imported.

The default source is Debian 13 (`debian-13`, main); Ubuntu 26.04 (`ubuntu-26.04`,
main and universe) is another catalogue source in `/etc/quarry-debian.conf`. The current
catalogue and local `.deb` importer accept `amd64`, `i386` and architecture-independent
`all` packages. The list of 32-bit packages is loaded on demand. Other architectures
are not supported by this importer, and an accepted package may still need
dependencies that are unavailable. The downloaded-program launcher recognizes
little-endian x86-64 and 32-bit x86 ELF. Prefer packages built for the configured
distribution and release.

Both distributions put their libraries in the same directory, so do not mix them.
Before changing the configuration, use `quarry list` to identify all installed
`debian-` packages. Remove them, including their runtime, using the package manager;
review the removals (see [Quarry](quarry.md#everyday-use)). Do not remove library files
by hand. Existing AppImages may need the runtime installed again.

After those packages are removed, edit the existing `[source]` section of
`/etc/quarry-debian.conf` as an administrator. For example, to choose Ubuntu:

```ini
[source]
distribution = ubuntu-26.04
```

Use `debian-13` to choose Debian instead; the same removal requirement applies
when switching back. Do not add a second distribution or change signature
settings or keys.

After the change, run `doas quarry sync` and wait for a successful refresh
before installing or importing more programs. If the refresh fails, the
saved catalogue may still contain the previous distribution's packages.
For a known catalogue package (not a local `.deb`), replace `NAME` with its
package name in `quarry-debian info debian-NAME`. The `Source:` line should
name the chosen distribution. Do not continue with foreign installs until
both the refresh has succeeded and that label matches.

## How it works

Debian keeps its libraries in `/usr/lib/x86_64-linux-gnu`, and starts programs with the loader
`/lib64/ld-linux-x86-64.so.2`. Andesite has neither: its own libraries are in `/usr/lib`, and its
loader is `/lib/ld-musl-x86_64.so.1`. The two never meet. So a Debian package can be installed at
the places that it was made for, and the kernel starts its programs as it starts any other.

32-bit programs are the same again: their libraries are in `/usr/lib/i386-linux-gnu`, their loader is
`/lib/ld-linux.so.2`, and Andesite's kernel can start them.

What is left is to turn a Debian package into an Andesite one:

```
quarry ──► helper.py (root) ──► worker.py (user quarry-debian) ──► .qpk files and an index
   ▲                                                                    │
   └──── checks them again (foreign.c), installs, tracks, removes ◄─────┘
```

1. `/etc/quarry.d/debian.repo` describes a repository with two more keys than others have:
   `foreign = debian` says that all its packages are named `debian-…`, and `helper = …` names a
   program that fills it. Quarry calls the helper with `sync` when it refreshes its indexes, with
   `prepare NAME…` when a name is to be installed, and with `clean` afterwards.
2. The helper gives up root at once. Its worker reads the distribution's signed index, chooses the
   packages that are needed and not here, downloads them, and writes each as a `.qpk`.
3. Quarry does the rest. The packages have owners, sizes, dependencies and configuration files
   like all others, so `upgrade`, `remove --autoremove`, `verify`, `owner` and Software need to
   know nothing about Debian.

What the worker changes in a package (`src/debian/convert.py`):

* A file that Andesite has is left out, and so is a command that some Andesite package offers
  (`git`, `python3`, `htop`…). The package that has it becomes a dependency instead.
  `src/debian/resolve.py` lists the packages that Andesite stands in for altogether, such as
  systemd, D-Bus, PipeWire, fontconfig's configuration and the icon themes.
* No install script is run or kept. The few things in them that programs cannot do without are
  done here. Links that a script makes with `ln -s` or `update-alternatives`, and settings that it
  puts into `/etc` with `ucf`, are read out of its text; variables and loops count when their words
  are fixed. LibreOffice's configuration and PHP's list of modules are made as their scripts would.
* A trigger writes what depends on several packages: the caches of GTK 3, the translations of
  glibc, TeX's index of files, font maps and formats (`src/debian/tex.py`), and the certificates
  that Andesite trusts, in Java's own format. Debian's programs for this run as `quarry-debian`.
* C headers that musl or Linux have in `/usr/include` too go to `/usr/include/x86_64-linux-gnu`, where
  Debian's compilers look first. So they never mix the headers of the two C libraries.
* Games go from `/usr/games` to `/usr/bin`. `/usr/games` is a link to it, for those that are started by their whole path.
* All files of one install get the same time. Guile (GnuCash, LilyPond) and Emacs compare the
  times of a program and its compiled form, and compile it again at each start if they differ.
* A 32-bit package is called `debian-i386-…`. Debian lets both of one library be installed at once
  and keeps what they share the same, so both can have the same file of documentation: the first one
  has it. A 32-bit package gets 32-bit libraries, and shares the packages that are the same for both
  (`Architecture: all`, `Multi-Arch: foreign`). The list of 32-bit packages is read the first time
  that something needs it, which Wine does.
* A script that begins with `#!/usr/bin/python3` or `perl` gets the distribution's own version,
  because its modules are for that one.
* The loader looks in `/usr/lib` last. That entry is taken out of it, so that it never takes a
  library of Andesite's for one of its own.

AppImages (`src/debian/appimage.py`) have no packages at all. They are unpacked once into
`~/.local/share/andesite/appimages`, which needs no FUSE and makes every later start faster, and get
an entry in Start. All of that happens as the user.

**X11.** labwc, the compositor, listens for programs that can only do X11, and starts Xwayland when
the first one opens a window. Xwayland itself comes from Debian, together with the first program
that could need it. Until then there is a socket and nothing else.

**Looks.** `andesite-session` implements the Settings part of the desktop portal
(`src/shell/shell/portal.c`) when the GNOME interface settings schema is available.
`org.freedesktop.appearance` reports the preferred colour scheme and, when available, the accent
colour. `org.gnome.desktop.interface` reports the interface settings: `session.c` mirrors the desktop's
colour scheme, text size, animations and cursor size, and sets Andesite's standard fonts and cursor
theme. It also updates GTK 3's dark/light preference and defaults `QT_QPA_PLATFORMTHEME` to `gtk3`
unless it is already set. Some Qt 5 programs still keep their own colours
(see [what does not work](#what-does-not-work)).

## Why this way

Four ways were tried on the same programs, or ruled out:

| | Runs | Cost | Why not |
|---|---|---|---|
| **Packages at their own places** (chosen) | GIMP, VLC, Inkscape, LibreOffice, Firefox, Meld, Qt and X11 programs, AppImages | No extra compatibility container or emulator for a dynamically linked Debian ELF; uses its glibc loader | |
| A tree of its own, and a wrapper that starts the loader with a list of libraries | 1 of 6 of the same programs | 36 ms more at every start | `/proc/self/exe` is then the loader, so Electron and others do not find their files; absolute paths such as `/usr/lib/libreoffice` lead nowhere; a program that starts another one leaves the tree |
| A container (bubblewrap) with a whole Debian | most | 3 ms at a start; a second system on disk | not wanted: programs are shut in, or see a system that is not this one |
| `gcompat`, which pretends to be glibc on musl | small command-line programs | none | no C++ library, no versioned symbols, none of the libraries that a program with a window needs |

Of 631 packages that were laid over Andesite, no library had the path of one of Andesite's. Most of
what was there twice was the same in both: icons, MIME types, translations.

## What runs

`tests/debian/programs.txt` lists 253 everyday programs of every kind and toolkit, and
`survey.sh` installs them and looks whether each opens a window, or does its work on the command
line. On Debian 13 (1 January 2027) 242 did, and building a program with Debian's compiler works
since then. The others:

* GParted needs the administrator. Andesite starts it since 2 January, after a password ([shell.md](shell.md#programs-that-need-the-administrator)).
* BleachBit has a second menu entry for root, which came first, and SuperTux looks for its files in the
  wrong place (`/usr/bin/share/games`). Both open since then, and so does GHC, which has its packages in `/var`.
* Yakuake crashes, because it asks Plasma's service for global shortcuts, and nothing else could open its window.
* Flameshot has only an icon in the tray. The taskbar shows those since then (`src/shell/shell/tray.c`), and its menu opens.
  It takes no picture yet: it asks the desktop's portal for one, and Andesite's has only the settings.
* GNOME Disks, EasyEffects, Extreme Tux Racer, Frozen Bubble and Warzone 2100 want a sound card,
  a graphics card or a system service that the test does not have. They were not tried elsewhere.

Programs from their projects' own pages were tried too: of 11 `.deb` files and 5 AppImages, all but
Cura opened (it needs OpenGL through X11, which the test did not have then). Those made with Electron go
through Xwayland when there is no 3D, as in most virtual machines, because many of them show no
window on Wayland then (`andesite-electron`).

### Check the seven uncertain cases

The survey also saw GNU Radio crash after opening a window. In addition to that case, the collector
covers GNOME Disks, EasyEffects, Extreme Tux Racer, Frozen Bubble, Warzone 2100 and Cura.

To repeat the seven uncertain cases on a normally started Desktop, use the ISO and signed package
repository from **one test build that includes the foreign application changes in #524**. An older
ISO paired with newer packages is not a test of that system. Record the build's source commit and
the SHA-256 of its ISO and repository index from the build evidence:

```sh
python3 -B tests/debian/boot.py "$ISO" "$REPO" f4-gnome-disks --f4 --f4-app gnome-disks --trial-pin "$PIN" \
    --iso-sha256 "$ISO_SHA256" --repo-index-sha256 "$INDEX_SHA256"
```

Use `--f4-plan` in place of `--f4` to check the supplied inputs without starting a guest.
Use one `--f4-app NAME` and a new output directory per invocation for independent results.
Multiple cases in one guest share previously installed packages. The collector starts the named
command directly, so check the Start launcher separately. For Cura, supply a known free AppImage as
`--cura-appimage FILE --cura-sha256 DIGEST`. The test will not choose or download an AppImage
from elsewhere. The guest requires the repository's signature; do not combine artifacts from
different test builds or use an unsigned repository.

This is evidence collection, not an automatic compatibility verdict. The programs start as the
disposable live guest's ordinary UID; that account has passwordless `doas`, and same-UID programs
can write the guest's serial evidence channel. This is not a sandbox for untrusted programs or an
adversarial acceptance test: use only free programs from the checked Debian repository or the
explicitly supplied Cura fixture, and never use a real installation or user home for this test.

The collector records the host and virtual hardware, guest services and audio graph, the launcher's
state and last words, and two pictures after each launch. Picture paths in `f4-observations.json`
are relative to its directory. Each update replaces the previous report only after writing the new
one. Even when collection finishes successfully, check the launcher status and last output for an
early exit. This virtual machine uses unaccelerated virtio graphics and an emulated HDA device with
a silent backend. It cannot establish audible playback, physical GPU acceleration or usable controls.

### 3D and video

These draw on the graphics card, as programs of Andesite do: OpenGL on Wayland and, through Xwayland, on X11, for
64-bit and 32-bit programs; Vulkan; WebGL in Chromium; and Direct3D in Wine, which turns it into OpenGL.
It was tried on a started image with QEMU's virtual card (2 January 2027: `glxinfo`, `glxgears`, `glmark2`, `vkmark`,
DXVK 2.6.1 and a small Direct3D 9 program). That card has no Vulkan of its own, so Vulkan ran there on the processor.
Without a card that can do 3D all of them run on the processor, except WebGL, which Chromium then leaves out.

Programs with a window that decode video get Debian's drivers for that, `va-driver-all`, about 21 MB. Debian itself only
recommends it. A tool like `ffmpeg` alone does not get it, because all that draws would come along, some 350 MB:
`quarry install debian-va-driver-all`.
Whether the card then decodes depends on the program: some have a setting for it.

## What it costs

Historical trial on GitHub's machines using Debian 13's packages (1 January
2027). The reported installation and compositor timings describe that test
environment, not expected results on older or newer physical computers.
They are not paired application startup measurements against native Debian:

| | |
|---|---|
| The first list | 4 to 6 s when Software is first open: 23 MB to download, 56 MB on the disk, 68,922 packages and 2,045 programs |
| GIMP, LibreOffice Writer and Calc, VLC, Inkscape, Meld, FeatherPad, Chromium, Firefox and xterm at once | 589 packages, 2.1 GiB on the disk, about a minute with the download |
| GIMP alone, from Software | 183 MB to download, 776 MB on the disk, 18 s |
| Wine, with its 32-bit half | 197 packages, 171 of them 32-bit, 1.9 GiB on the disk |
| Starting a Debian program | Kernel execution with the glibc loader for a dynamically linked ELF; no paired app startup-time comparison with Debian is established here |
| A system that never uses it | `quarry-debian` and `gpgv` on the disk, 0.8 MB, all else that it needs is there anyway; no process more; the compositor is ready 3 ms later (47 instead of 44 ms) and takes 0.5 MB more memory, because it can now talk to Xwayland; 0.4 MB more on the disk |

## What is checked

* The list of packages (`InRelease`) must carry a good signature by a key that came with
  `quarry-debian`, and no bad or expired one. Origin, code name and age must be right, so that an old
  list cannot be passed off as new. There is no switch to go on without.
* The list names the SHA-256 of each index, and the index that of each package. Both are checked
  before anything reads the file.
* Foreign files are read by a user without rights (`quarry-debian`), never by root.
* Quarry does not trust its helper. For these packages `src/quarry/foreign.c` refuses an install
  script; names, provides and replacements outside `debian-…`; files that are setuid, setgid or
  writable for others; libraries in `/usr/lib` itself; and every place that the system starts
  something from: services, D-Bus and polkit files, udev rules, kernel modules, PAM, profile
  scripts, cron, what Andesite's Python loads by itself, quarry's own files and more. A link that
  leads from an open place to one of these does not help.
* Files of an Andesite package are never replaced. Where one of these packages has the same file,
  quarry keeps Andesite's in place, whichever of the two was installed first.
* A `.deb` file or an AppImage that somebody downloaded has no signature that could be checked.
  Software says so.

## What these programs can reach

**They are not shut in.** A program from Debian, a `.deb` file or an AppImage can do what any
program of the same user can: read and change the files in the home directory, use the network, see
the other programs of that user. It cannot do more than that: it gets no rights of root, and its
package could not bring any. Programs that use X11 can also see the windows and keys of other X11
programs, as everywhere, but not those of Wayland programs.

## What does not work

* **Programs that change the system as root** through `pkexec`: only those in the list of `andesited`, which has
  GParted ([shell.md](shell.md#programs-that-need-the-administrator)). Menu entries that call `pkexec` themselves are
  left out. BleachBit works for the user's own files.
* **Services.** systemd units are left out. A package that is a server (`postgresql`, `docker.io`)
  installs its programs, and nothing starts them. Andesite's own packages have dinit services.
* **Programs that need setuid** or file capabilities, unless Andesite has the tool itself.
* **Drivers and kernel modules**, including NVIDIA's own driver: programs from Debian use the
  cards that Mesa knows.
* **Packages of Fedora, Arch and others.** Their libraries are in `/usr/lib64` or `/usr/lib`, where
  Andesite has its own. Their programs still run if somebody only downloads the program: the
  libraries of `debian-runtime` serve it as well.
* **Steam** has not been tried: installing it accepts terms. The 32-bit libraries that it asks for
  can be installed.
* **AppImages of the first format** (before 2017).
* **Plug-ins across the two.** A GTK or Qt theme engine, an input method or a sound plug-in of
  Andesite's is built for musl and does not load into these programs. Dark and light, fonts, icons,
  the clipboard, notifications and sound work: they go through files, D-Bus, Wayland and PipeWire's
  socket.
* **Some programs keep their own colours**: those made with Qt 5, such as VLC, stay light, and Meld
  and a few others have a setting of their own for it.

## Where things are

| | |
|---|---|
| `src/quarry/repo.c`, `foreign.c` | the two keys, the calls of the helper, and what quarry refuses |
| `src/debian/` | the helper: `distributions`, `archive` (signatures, index), `versions` (versions and dependencies), `resolve`, `convert`, `worker`, `helper`, `command` (`quarry-debian`), `appimage`. Not joined to the rest yet: `rpm`, `archpkg`, `sonames`, `units` |
| `packages/quarry-debian/` | its package: keys, configuration, trigger |
| `src/shell/software/foreign.c`, `appimage.c` | the pages in Software |
| `src/shell/shell/portal.c`, `session.c` | dark and light, accent colour and fonts; the variables that programs get |
| `/var/lib/quarry-debian/repo` | what the helper made for quarry |
| `/var/cache/quarry-debian` | the worker's directory: catalogue, icons, downloads |

## Tests

Run these developer checks from the repository root as a regular user.
`make test-debian` exercises generated packages, signatures, dependency
resolution and AppImages. It needs Python 3, gpg, gpgv, curl, zstd and
squashfs-tools and local loopback HTTP sockets, but no Internet connection
or ISO. Without `QUARRY` set it skips the installation integration test.

For the foreign-package checks in Quarry itself and the integration test,
build and test Quarry first. With the default build directory:

```sh
tests/quarry/run.sh Foreign
make test-debian QUARRY="$PWD/build/test/quarry-plain/quarry"
```

The runner builds plain and sanitizer-enabled test binaries; when using a
different `ANDESITE_BUILD` directory, adjust the path to the plain binary.
See [developer build requirements](building.md#check-a-change).

For Software's pages, use the full [development desktop build](shell.md#test-the-desktop-on-a-development-host)
and [mock session prerequisites](shell.md#run-the-uninstalled-desktop), plus
at-spi2-core for the accessibility driver. Leave `MOCK_HOME` unset so the
runner uses its temporary home:

```sh
python3 -B tests/software/test_foreign.py build/desktop
```

Replace `build/desktop` if your Meson build is elsewhere. This test uses
mock catalogue, AppImage and package-service responses; it does not install
or launch real foreign programs.

The following developer trial requires root and the network. It changes the
supplied root and installs and starts real foreign programs without booting
that system. Use **only a disposable test VM** with an expendable, separately
unpacked Andesite root and its matching package repository at `ROOT/srv/repo`.
Never use `/`, a live or personal installation, or a root containing personal
files or shared/mounted host disks. Substitute that expendable directory for
`ROOT`:

```sh
sudo bash tests/debian/trial.sh ROOT
```

`trial.sh` uses test-specific configuration. Its results are useful smoke-test
evidence for changes to `resolve.py`, `convert.py` or `foreign.c`, and before
moving to another release of Debian. They do not verify normal boot, signed
updates, the application's full functionality, sandbox behavior or physical
hardware. Do not alter normal system trust or sandbox settings for this test.
