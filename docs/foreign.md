# Programs from other distributions

Andesite is built with the C library musl. Most Linux programs that can be downloaded are built
for glibc, and expect libraries in places where Andesite has none. This page describes how they
run on Andesite all the same: directly, as ordinary programs, without a container, an emulator or
a second system beside this one.

Nothing of it is installed at first, and a system that does not use it runs no extra process. What
every system gets is the compositor's ability to start Xwayland later: three small libraries and
about 3 ms at the start of a session ([What it costs](#what-it-costs)).

## Using it

* **Software → Programs from Debian → Turn On** installs the package `quarry-debian` and gets the
  list of programs. They are then in the categories and in the search, marked *Debian*. They are
  installed, updated and removed like all others, and open from Start.
* **A `.deb` file** opens in Software, which shows what it is and what else it needs.
* **An AppImage** opens in Software the first time, with a warning that nobody has checked it.
  *Add to Start* unpacks it. From then on a double click on the file starts it at once.
* **Another downloaded program** runs when its libraries are here: `quarry install debian-runtime`
  gets those that most need, and so does the first AppImage. A 32-bit one needs `debian-runtime32`.
* **A Windows program** (`.exe`, `.msi`) opens with Wine, or shows Wine's page in Software when it
  is not installed.

On the command line:

```sh
quarry install quarry-debian && quarry sync
quarry-debian search paint          # look through Debian's packages
quarry-debian info debian-gimp      # what it is, and what else it needs
quarry install debian-gimp ./downloaded.deb
quarry upgrade                      # updates Debian's packages too
andesite-appimage add Joplin.AppImage
```

Updates are downloaded and prepared when they are found, by the daily check for updates or by
`quarry sync`, and wait on the *Updates* page like all others.

`/etc/quarry-debian.conf` chooses the distribution: `debian-13` or `ubuntu-26.04`. Both put their
libraries in the same directory, so there is one at a time.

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
* Games stay in `/usr/games`, where some look for their files, with a link in `/usr/bin`.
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

**Looks.** Most programs ask the desktop portal whether they should be dark. `andesite-session`
answers that one question (`src/shell/shell/portal.c`) and writes the same into GTK 3's settings
file. Qt's programs follow GTK 3.

## Why this way

Four ways were tried on the same programs, or ruled out:

| | Runs | Cost | Why not |
|---|---|---|---|
| **Packages at their own places** (chosen) | GIMP, VLC, Inkscape, LibreOffice, Firefox, Meld, Qt and X11 programs, AppImages | none: the kernel starts the program | |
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

* BleachBit and GParted start through `pkexec`, which Andesite does not have.
* SuperTux looks for its files in the wrong place, and Yakuake crashes without Plasma.
* Flameshot only has an icon in the tray, which the taskbar does not show.
* GNOME Disks found no UDisks, EasyEffects found no PipeWire, and Frozen Bubble and Extreme Tux
  Racer found no sound. Warzone 2100 stopped in its start script (`bwrap: execvp /sys`).
* GNU Radio opened a window once, then crashed; the reason is not known.

These are observations from the survey, not from a normally started system with its services,
sound and graphics. None of these entries establishes that the program works on that system.

Programs from their projects' own pages were tried too: of 11 `.deb` files and 5 AppImages, all but
Cura opened (it needs OpenGL through X11, which the test does not have). Those made with Electron go
through Xwayland when there is no 3D, as in most virtual machines, because many of them show no
window on Wayland then (`andesite-electron`).

To repeat the seven uncertain cases on a normally started Desktop, take the ISO and signed package
repository from the **same** test build of this branch (including `quarry-debian`). Record that
build's source commit and the SHA-256 of its ISO and repository index:

```sh
tests/debian/boot.py "$ISO" "$REPO" f4-evidence --f4 --trial-pin "$PIN" \
    --iso-sha256 "$ISO_SHA256" --repo-index-sha256 "$INDEX_SHA256"
```

Use `--f4-plan` in place of `--f4` to check the supplied inputs without starting a guest.
Repeat `--f4-app NAME` to select cases (see `--help`); for Cura, supply a known free AppImage as
`--cura-appimage FILE --cura-sha256 DIGEST`. The test will not choose or download an AppImage
from elsewhere. The guest requires the repository's signature; do not combine artifacts from
different test builds or use an unsigned repository.

This is evidence collection, not an automatic compatibility verdict. The programs start as the
disposable live guest's ordinary UID; that account has passwordless `doas`, and same-UID programs
can write the guest's serial evidence channel. This is not a sandbox for untrusted programs or an
adversarial acceptance test: use only free programs from the checked Debian repository or the
explicitly supplied Cura fixture, and never use a real installation or user home for this test.

It records the host and virtual hardware, guest services and audio graph, the launcher's state and
last words, and two pictures after each launch, in a new output directory. Picture paths in
`f4-observations.json` are relative to that directory; keep its `foreign-f4/` subdirectory when
moving the report. Earlier observations remain saved if a later screenshot, guest command or
cleanup fails. The HDA sound device and PipeWire can be examined, but this QEMU configuration
does not prove audible sound, gameplay, hardware-accelerated
OpenGL, or functionality of a window's controls. A missing prerequisite is recorded as blocked,
not as a working program. Review the pictures and log before changing the survey claims above.

## What it costs

Measured on GitHub's machines with Debian 13 (1 January 2027):

| | |
|---|---|
| Turning it on | 6 s from the click in Software, with the list of 68,922 packages and 2,045 programs |
| GIMP, LibreOffice Writer and Calc, VLC, Inkscape, Meld, FeatherPad, Chromium, Firefox and xterm at once | 589 packages, 2.1 GiB on the disk, about a minute with the download |
| GIMP alone, from Software | 183 MB to download, 776 MB on the disk, 18 s |
| Wine, with its 32-bit half | 197 packages, 171 of them 32-bit, 1.9 GiB on the disk |
| Starting a program | as on Debian: nothing stands between the kernel and the program |
| A system that never turns it on | no process more; the compositor is ready 3 ms later (47 instead of 44 ms) and takes 0.5 MB more memory, because it can now talk to Xwayland; 0.4 MB more on the disk |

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
  scripts, cron, quarry's own files and more.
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

* **Programs that change the system as root** through `pkexec`, such as GParted and BleachBit's second
  entry: Andesite has no polkit.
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
| `src/debian/` | the helper: `distributions`, `archive` (signatures, index), `resolve`, `convert`, `worker`, `helper`, `command` (`quarry-debian`), `appimage` |
| `packages/quarry-debian/` | its package: keys, configuration, trigger |
| `src/shell/software/foreign.c`, `appimage.c` | the pages in Software |
| `src/shell/shell/portal.c`, `session.c` | dark and light, accent colour and fonts; the variables that programs get |
| `/var/lib/quarry-debian/repo` | what the helper made for quarry |
| `/var/cache/quarry-debian` | the worker's directory: catalogue, icons, downloads |

## Tests

```sh
make test-debian                          # conversion, signatures, choice, AppImages; no network, no root
tests/quarry/test_quarry.py Foreign       # what quarry refuses
tests/software/test_foreign.py BUILD      # the pages in Software
sudo tests/debian/trial.sh ROOT           # real programs from Debian on an unpacked Andesite
sudo tests/debian/survey.sh ROOT tests/debian/programs.txt   # does each of these open a window?
```

`trial.sh` needs the network and a few minutes. Run it when `resolve.py`, `convert.py` or
`foreign.c` changes, and before moving to another release of Debian.
