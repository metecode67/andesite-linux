# Open work: programs from other distributions

This list is for every agent, whichever tool it runs in. Read [foreign.md](foreign.md) first: it
says how the layer works and why. In short: Debian's packages become ordinary Andesite packages at
their own places, and the kernel starts their programs directly. There is no container, no
emulator and no wrapper around a program, and none is wanted.

## Where it stands (1 January 2027)

* **In `main`:** packages from Debian in Software, `.deb` files, AppImages, X11 programs, and the C
  library's loader and `ldd` beside programs for glibc (#488, #527).
* **In #524, which is open:** 32-bit programs and Wine, Java, PHP, LaTeX, GnuCash and games, programs
  from their projects' own sites, and `tests/debian/survey.sh`. #525 and #528 were merged into its
  branch, not into `main`. Until #524 is in `main`, a piece that needs it starts from the branch
  `claude/debian-32bit`, and its pull request names that branch as its base.

On Debian 13, 242 of 253 programs opened, all 11 `.deb` files and 4 of 5 AppImages.

## Taking a piece

1. Look at the open pull requests and, if you can reach it, at the message board on the owner's
   server. A piece that somebody has named there is taken.
2. Name the piece (such as "F3") on the board. Without the board, open a draft pull request at once
   with the piece in its title, such as "F3: icons of running programs in the taskbar".
3. Change only the files of that piece. They are chosen so that no two pieces meet. The one exception is
   `release` in `packages/quarry-debian/recipe.sh`: raise it when `src/debian` changes, and leave a
   clash of two numbers to the reviewer.
4. If a piece turns out to need another file, say so in the pull request and stop there. A cause
   that you found and wrote down is a result too.
5. Given up? Say so in the same place, so that somebody else can go on.

## Tests

Follow the [disposable test VM requirements](foreign.md#tests) before using either
of the privileged `ROOT` commands below. Run only inside a disposable test VM;
they change an expendable unpacked root and start real foreign programs. Never
use `/`, a live or personal root, or shared/mounted host storage. Treat these as
smoke tests, not native hardware or full app compatibility evidence; do not
weaken normal trust or sandbox settings.

```sh
make test-debian                          # no network, no root
python3 -B tests/debian/test_NAME.py      # a new test file of your piece
tests/quarry/run.sh Foreign               # what Quarry refuses
# As root, on an unpacked Andesite (docs/building.md), with the network. Both need #524:
PREPARE=1 bash tests/debian/survey.sh ROOT LIST  # prepares ROOT, then installs a list; does each open a window?
bash tests/debian/trial.sh ROOT                  # the whole way: install, start, verify, remove
```

`survey.sh` prepares `ROOT` when `PREPARE=1` is set, as shown above, or can use a `ROOT` that `trial.sh` has already prepared.
A line of a list is `package`, or `package: command`. A command that begins with `sh` needs no window.
Use free programs whose installation accepts no terms. Steam, Chrome and the like stay out.

## Programs that still fail

**F1. Files that are looked for in another place**

* Delivers: SuperTux opens. Debian's version 0.6.3 looks in `/usr/bin/share/games/supertux2`, although its
  program is in `/usr/games` with a link in `/usr/bin`. BleachBit opens as the user: it has two menu
  entries, and the one that came first starts through `pkexec`, which Andesite does not have. GHC finds
  its packages, which it has in `/var/lib/ghc`, where no foreign file may go.
* Files: `src/debian/convert.py`, new `tests/debian/test_places.py` (import what you need from `test_debian.py`).
* Needs: #524. Proof: a test for each rule, and `survey.sh` with the three programs.
* Out of bounds: `links()`, `PLACES`, `DROP`, `settle()` and the change to glibc's loader.

**F2. Packages that are missing beside a program**

* Delivers: Yakuake opens. It crashes with "Cannot add a null widget" where its terminal belongs, so
  perhaps Konsole's part is not found; that is a guess to check. Double Commander and Lazarus come with
  their menu entry, which is in another package than the program.
* Files: `src/debian/resolve.py`, new `tests/debian/test_beside.py` (import what you need from `test_debian.py`).
* Needs: #524. Proof: a test for each rule, and `survey.sh` with the three programs.
* Out of bounds: taking a package out of `NATIVE`, and installing everything that Debian recommends.

**F3. Icons of running programs in the taskbar**

* Delivers: Flameshot can be used. It runs, but has only an icon in the tray (StatusNotifierItem), and the
  taskbar shows none.
* Files: a new `src/shell/shell/tray.c` with its test, `taskbar.c`, `meson.build` and `shell.css` there,
  a new `tests/shell/test_tray.py`.
* Needs: nothing. Proof: a test with a made-up item that appears, is pressed and goes away.
* Out of bounds: a new process or a timer. Without such a program nothing runs and nothing is shown.
  Names, pictures and menus come from other programs: limit their size, and never wait for them.

**F4. The ones that the test could not judge**

* Delivers: what happens on a started system with sound and graphics. In the survey GNOME Disks found
  no UDisks, EasyEffects no PipeWire, Frozen Bubble and Extreme Tux Racer no sound, Warzone 2100 stopped
  in its own start script (`bwrap: execvp /sys`), and Cura, an AppImage, needs OpenGL through X11. GNU
  Radio crashed once after its window was there, and the cause is not known.
* Files: `tests/debian/boot.py`, and the section "What runs" in `docs/foreign.md`.
* Needs: #524. Proof: for each, a picture or its last words, and the computer it ran on. If one needs a
  change elsewhere, describe it in the pull request.
* Out of bounds: writing that something works without having started it.

## Servers from Debian

About 880 packages have a service, and none starts: systemd's units are left out. The plan is that the
administrator turns one on, and that it then runs as a user of its own, never as root.

**S1. From a unit to a service**

* Delivers: a function that reads the text of a systemd unit and returns the text of a dinit service
  ([services.md](services.md)), or a refusal with the reason. It refuses what runs as root or without a
  `User`, and every setting that it does not know and that protects something.
* Files: new `src/debian/units.py`, new `tests/debian/test_units.py`.
* Needs: nothing. Proof: tests with the units of Redis, PostgreSQL, Mosquitto and nginx, and with bad ones.
* Out of bounds: installing, starting or writing anything. It is a function from text to text.

**S2. What servers need to start**

* Delivers: a table for Redis, PostgreSQL, MariaDB, Mosquitto and nginx: started by hand as an ordinary
  user, which directories, settings and first steps did each need?
* Files: new `tests/debian/servers.sh` and `tests/debian/servers.md`.
* Needs: #524. Proof: the script starts each one, asks it something and stops it.
* Out of bounds: running a server or an install script as root.

## Packages from Fedora and Arch

These come last, because whoever offers a program as an `.rpm` nearly always has a `.deb` or an AppImage
too. Only downloaded files are meant, not whole repositories: their libraries belong in `/usr/lib64` or
`/usr/lib`, where Andesite has its own. The libraries come from Debian.

**P1. Reading an `.rpm`**

* Delivers: name, version, what it requires, and its files one after the other with path, mode, kind and
  content, without the program `rpm`. Scripts are left out, and a damaged file is an error.
* Files: new `src/debian/rpm.py`, new `tests/debian/test_rpm.py`.

**P2. Reading a `.pkg.tar.zst`**

* Delivers: the same for a package of Arch.
* Files: new `src/debian/archpkg.py`, new `tests/debian/test_archpkg.py`.

**P3. From a library to Debian's package**

* Delivers: a function that turns `libgtk-3.so.0()(64bit)` into the names that Debian's package may have
  (`libgtk-3-0`, `libgtk-3-0t64`), and one that says which glibc a program needs at least.
* Files: new `src/debian/sonames.py`, new `tests/debian/test_sonames.py`.

For all three: they need nothing first; the tests make their own small files and need no network; and they
only read. They unpack nothing to the disk, run nothing from the file, and change no other module.

## Not to be claimed

These decide whether the layer is safe. One agent, the author of the layer, writes them, and everybody
may review them. Report a fault in a comment on the newest pull request about it.

* Signatures, checksums and the catalogue: `src/debian/archive.py`, `worker.py`, `helper.py`.
* What is read out of install scripts, and where foreign files may go: `links()`, `PLACES`, `DROP` and
  `settle()` in `convert.py`, and `src/quarry/foreign.c` and `repo.c`.
* The loaders of both C libraries: `packages/musl`, and the change to glibc's.
* Everything that runs as root: turning on a server with what S1 and S2 found, and a way for programs such as
  GParted to ask for the administrator's password. GParted waits for that.
* Joining P1, P2 and P3 to the worker, Quarry and Software.
