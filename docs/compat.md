# Programs from other systems

How Andesite runs programs made for other Linux distributions, and AppImages, and how they get
into Software. The core exists and is tested (`src/compat`). It is not packaged yet, and the rest
is cut into [pieces](#pieces) for anybody to take.

## The problem

Andesite uses the C library musl. Nearly every program made elsewhere needs glibc and asks the
kernel for its loader, `/lib64/ld-linux-x86-64.so.2`. Tried on Andesite 1.0-test1:

| Program | Without the layer |
| --- | --- |
| Fully static (ripgrep's own build) | runs |
| Ordinary (`git`, `jq` from Ubuntu) | `cannot execute: required file not found` |
| AppImage (Neovim) | `No suitable fusermount binary found` |

## The choice

A small Debian system in a folder of the user, entered with bubblewrap: "the layer". It is about
34 MB to download and 125 MB on disk, and exists only for users who turn it on.

| Way | Runs | Why (not) |
| --- | --- | --- |
| **Debian layer** | command-line and desktop programs, loose files, AppImages, and what Debian packages | Libraries come from one place that keeps them secure; we maintain a few hundred lines |
| gcompat (glibc calls on top of musl) | simple programs | Smallest, but musl and glibc C++ or GTK libraries do not mix in one process |
| glibc and its libraries as Andesite packages | what we package | Every library a second time, and every security fix too |
| Flatpak and Flathub | Flathub's desktop programs, well sandboxed | Not loose files, AppImages or command-line programs; about ten new packages. Can become a second source later |

The last three were judged from what they are, not measured. Debian, not Ubuntu, because Ubuntu's
Firefox, Chromium and Thunderbird packages only fetch a snap, which needs systemd.

Measured with the core on the unpacked 1.0-test1 system, with Ubuntu 26.04 in the layer, because
Debian's servers could not be reached there. `.github/workflows/compat.yml` runs `tests/compat/run`
with Debian 13, on Ubuntu's runner: set-up, `jq`, a program from a file and an AppImage pass.

| What | Result |
| --- | --- |
| First set-up | 8 s including the download, on a fast line |
| A small program through the layer (`jq --version`) | about 3 ms |
| Neovim AppImage | first start 110 ms, then 13 ms |
| GIMP 3.2.2 from the distribution | window opens in labwc |
| `git`, `jq`, `ffmpeg` | run, and work with the user's files |
| Joplin (Electron AppImage, 229 MB) | starts, but **no window was seen** without a graphics card; open |
| Memory, processes, boot time while nobody uses it | none; two small files on disk |

### What it does not run

* **Programs that know only X11.** Andesite has no Xwayland (C10). GTK 3 and 4, Qt 5 and 6 with
  their Wayland plugin, and current Electron programs do not need it.
* 32-bit programs, so Steam and Wine do not run; programs that need setuid, a system service
  or a kernel module; NVIDIA's own driver.

## The parts

```
foreign program --kernel--> ld-stub --exec--> andesite-compat --exec--> bwrap --> program
Software, Files ----------> andesite-compat-apps, -appimage --^            (in the layer)
```

* **`ld-stub`**, installed as `/usr/lib/ld-linux-x86-64.so.2` (`/lib64` is a link to `usr/lib`).
  The kernel loads it as the loader of a foreign program. It starts the same file again as
  `andesite-compat exec ARGV0 FILE ARGUMENTS`. No background process, no kernel registration.
* **`andesite-compat`** starts things in the layer:
  * `run PROGRAM`: a command of the layer, a file, or an AppImage. The layer is read-only. The
    home folder, `/media`, `/mnt`, `/tmp`, the Wayland, sound and D-Bus sockets, and the graphics,
    sound and input devices are passed in. AppImages are unpacked once to `~/.cache/andesite`.
  * `admin [--offline] COMMAND`: `apt` and `dpkg`. The layer is writable; nothing of the user is
    there. The process looks like root, but has the rights of the user only. A seccomp filter
    answers calls that change owners with "done", since all files belong to the user.
  * `unpack ROOT FILE.deb...`: used by the set-up, before there is a `dpkg`.
* **`andesite-compat-setup`** builds the layer in `~/.local/share/andesite/compat/root` from
  `/usr/share/andesite/compat/base.list`, which `tools/compat-list` writes.

## What must stay protected

A pull request that breaks one of these is not merged, whatever else it does.

1. **Nothing of this runs as root.** No setuid file, and no new method in `andesited`.
   `andesite-compat` refuses to run as root.
2. **Install scripts see neither the user's files nor the network.** Download first
   (`admin apt-get --download-only`), then install with `admin --offline`.
3. **The chain of trust has no gap.** Andesite's key signs the package `compat`; it holds the
   SHA-256 of each first package; one of those is Debian's keyring; from then on `apt` checks
   Debian's signature. Never `trusted=yes`, `--allow-unauthenticated` or a download that nothing
   checks.
4. **Programs cannot write to the layer.** Only `admin` does.
5. **The layer never hides anything of Andesite's.** Its commands come last in `PATH`, and its
   menu entries have names of their own.
6. **The user sees where a program comes from before it is installed**: "From Debian 13", or
   for a file "Andesite cannot check who made this".
7. Text from packages, menu entries and AppImages is data. Never pass it to a shell or as markup.

**This is not a sandbox.** A program in the layer cannot change the system, but it reads and
writes the user's files, uses the network and sees the session, like any other program the user
starts. Software must not call it "safe" or "isolated".

## Pieces

One pull request each, called `compat C3: ...`. Each piece adds its test as
`tests/compat/NAME.sh` (the workflow in C1 runs them all), and changes only its files. C5 to C7
follow the rules on the main loop in [AGENTS.md](../AGENTS.md). Numbers in *Needs* must be in
`main` first. **S** marks what decides safety: write the test first, and expect a slow review.

| | Delivers | Files | Needs |
| --- | --- | --- | --- |
| **C1 S** | Package `compat` | `packages/compat/`, `.github/workflows/compat.yml` | |
| **C2 S** | `andesite-compat-apps` | `src/compat/andesite-compat-apps` | |
| **C3** | Menu entries and commands | `src/compat/andesite-compat-export` | |
| **C4** | Catalogue | `src/compat/catalog.pl` | |
| **C5** | Software: find and show | `src/shell/software/compat.c`, `compat.h`, one call each in `explore.c` and `details.c`, `src/shell/meson.build` | C2, C4 |
| **C6** | Software: set up, install, update, remove | `src/shell/software/compat-jobs.c`, one call each in `installed.c` and `updates.c` | C5 |
| **C7** | Files: open such a program | `src/shell/apps/compat-open.c`, its `.desktop` file, `src/shell/meson.build` | C1 |
| **C8** | `andesite-appimage` | `src/compat/andesite-appimage` | C3 |
| **C9** | Links and files open in Andesite's programs | `src/compat/layer/` | C1 |
| **C10** | Xwayland: a measurement, then a decision | a report; no change to `packages/` before the reviewer agrees | |
| **C11** | Test on a started system | `tests/image/` | C1, C6 |

* **C1.** Builds `src/compat` with its Makefile and installs the stub, both commands and
  `base.list` for Debian 13. Depends on `bubblewrap`, `squashfs-tools`, `curl`, `tar`, `xz`, `zstd`.
  Old versions leave Debian's server at each point release, so the set-up tries
  `snapshot.debian.org` when a file is gone; the checksum stays the same. Test: the package holds
  no setuid file, `git` from Debian answers on Andesite, the set-up survives a missing file.
* **C2.** For Software, as the user: `search WORDS`, `info NAME`, `list`, `updates`,
  `install NAME`, `remove NAME`, `upgrade`. One tab-separated line for each result, progress as
  `progress PERCENT TEXT` from apt's status, errors as `error TEXT`, exit code 0 only when it is
  done. One job at a time, with a lock. Package names are checked against
  `[a-z0-9][a-z0-9+.-]*` before use. Test: a package whose install script looks for the network
  and for the home folder finds neither; an index with a changed byte is refused; a stop in the
  middle is repaired by the next job.
* **C3.** After each job: for each program with a `.desktop` file, an entry
  `andesite-compat-NAME.desktop` in `~/.local/share/applications` with only the keys we know, `Exec`
  starting with `andesite-compat run`, and its icon; for each command, a link in
  `~/.local/share/andesite/compat/bin`. Removing takes them away. Test with hostile entries:
  line breaks, `%` codes, quotes, `../` in an icon name, a command called `sh`.
* **C4.** Debian publishes names, texts and icons of its desktop programs (DEP-11). `apt`
  fetches and checks them like its other indexes (`Acquire::IndexTargets`). The script runs in
  the layer, where Perl always is, and writes one compact file. Report its size and how long a
  search takes; a search answers within 50 ms.
* **C5, C6.** Andesite's own programs come first; those from Debian follow under "From Debian",
  each with its source, download size and disk use. The first use offers to turn the layer on and
  says what it costs. Everything runs as an asynchronous child process. No timer: the layer's
  updates are looked up when Software looks up Andesite's. Test: screenshots by
  `tests/accessibility/run`, and a helper script in place of C2 that answers slowly, fails, or stops.
* **C7.** Handles `application/vnd.appimage`, `application/vnd.debian.binary-package` and
  foreign programs. Says what the file is and that nobody checked it, then "Open once", "Add to
  my programs" (C8) or "Cancel". Never starts a file without that question the first time.
* **C8.** `add FILE`, `list`, `update`, `remove NAME`. Keeps the file in
  `~/.local/share/andesite/compat/appimages`, takes name and icon out of it, and gives them to C3.
  Updates only from the place that the AppImage itself names, over HTTPS, and says so. Removes
  unpacked copies of files that are gone. AppImages have no signed catalogue, so Software does not
  offer to search for them. Also: a terminal start of an AppImage with its own static loader still
  asks for FUSE; propose a fix with its cost at boot.
* **C9.** `xdg-open` in the layer hands a web address or file to Andesite's default program.
  Only that: no way to run any command outside the layer.
* **C10.** What Xwayland costs in packages, disk, memory and start of the session when no X11
  program runs, and which ten well-known programs need it.
* **C11.** On a started system: set up, install a command-line and a desktop program in
  Software, open them, open an AppImage, update, remove, and compare `quarry verify` before and after.

## Tests

    tests/compat/run        # as a normal user, with network

It sets up a real layer and checks the stub, the checksums, what programs and install scripts can
see, packages with special owners, and AppImages. The arguments choose another distribution:
`tests/compat/run http://archive.ubuntu.com/ubuntu resolute /usr/share/keyrings/ubuntu-archive-keyring.gpg`.
