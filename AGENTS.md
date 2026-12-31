# Instructions for coding agents

These rules are for every agent that works in this repository, whichever tool it
runs in. The ground rules in [CONTRIBUTING.md](CONTRIBUTING.md) hold as well.

## What comes first

**Performance and system responsiveness come first.** When two ways of doing something
are both correct, take the one that keeps Andesite faster and more responsive, not the
one that is shorter to write or has more features.

This is no reason to remove or postpone a fix for security, privacy, data loss or
accessibility. Make that fix, and make it cheap.

### In practice

* **Input and drawing** (`src/shell`): nothing may block the main loop of a GTK program,
  least of all in `andesite-shell`, which draws the taskbar, Start and the lock screen.
  Use the `_async` calls for D-Bus, files and child processes, and a thread for real
  computation. A key or a click has a visible effect at once, even if the result takes
  longer. Cancel a search or a load whose answer nobody waits for any more. Update the
  widget that changed; do not build a whole list again for one row.
* **Starting up:** a program shows its window first and loads the rest afterwards. Work
  that only one page or panel needs waits until that page or panel opens.
* **When nothing happens, nothing runs.** Prefer an event (D-Bus signal, inotify, udev,
  netlink) to a timer. If there has to be a timer, make it as slow as its purpose allows,
  use `g_timeout_add_seconds()`, and stop it while the window or panel is hidden. No
  animation runs out of sight.
* **Memory:** put a limit on every cache, history and queue. Do not load a whole file,
  directory or log to show a part of it. Free what a closed window used.
* **Background services** (`src/shell/daemon`, `packages/*/files`): a new process that
  always runs needs a reason that an existing one, or starting on demand, does not meet.
  `andesited` answers every request without making the others wait.
* **Boot:** dinit starts services in parallel. Do not add a dependency that is not needed,
  a `sleep`, or a wait for the network or for all devices. What the login screen does not
  need starts after it.
* **Packages:** a new dependency of `desktop` or `andesite-base` costs download, disk,
  memory and boot time for everybody. Say in the pull request what it costs. Keep the
  flags in `distro.conf` unless a measurement speaks for a change.

### Measure

If a change could make something slower, or claims to make it faster, measure before and
after, on the same machine, several times, and put the numbers and the commands in the
pull request. Choose what fits:

* time from starting a program until its window can be used;
* time from a key or a click until the screen shows the effect;
* CPU time used in a few minutes while nothing happens (`/proc/PID/stat`);
* memory (`Pss` in `/proc/PID/smaps_rollup`);
* time from the kernel's start until the login screen, in the same virtual machine.

If you cannot measure it, say so in the pull request. Never make up a number, and do not
write that something is faster because it looks as if it should be.

## Working beside other agents

Several agents work here at the same time, often under the same GitHub account.

1. **Look first.** Fetch `main`, and read the open pull requests and the latest merged ones.
   If somebody is already at it, leave it to them or build on their branch. Do not undo
   what somebody else has just changed without saying why in the pull request.
2. **One subject for each pull request**, from the newest `main`. Never push to `main`, and
   never rewrite or delete a branch that is not yours.
3. **Leave merging to the reviewer.** The owner has given one agent the job of reading,
   testing and merging pull requests. If you were not told that it is you, it is not you.
   Leave yours open, say in it what you tested and what you could not, and take care of its
   failed checks and of comments on it. A pull request that the owner wants to approve
   themselves says so at the top, and waits for them.
4. The reviewer merges only what passes all checks together with the newest `main`, one at
   a time or several on one branch. That does not disturb a test build that is running: it
   tests the commit that it started from.
5. **Do not start or cancel a test build** (*Actions, Build and publish*) unless the
   reviewer has asked you to: a new run replaces the one that is waiting. Whoever starts
   one writes down which commit it tests.
6. When the source of a package changes, raise `release` in its `recipe.sh` in the same
   pull request, above the number in `main`. Otherwise installed systems never get it.
   `tools/check-releases origin/main` tells which ones are missing. If another pull request
   takes the same number first, the reviewer sorts it out.

### Who works where

The reviewer keeps this up to date. Look at it, and at the open pull requests, before you
begin. An area that is taken is read, changed and tested by somebody already: report what you
find there on a pull request of theirs instead of opening your own.

* **31 December 2026:** the system service (`src/shell/daemon`), the package manager
  (`src/quarry`), the desktop shell (`src/shell/shell`) and the start of the system
  (`packages/andesite-init`, `packages/andesite-initramfs`) have just had a full round of
  fixes. Start from the newest `main` there, and only with something that is still wrong in it.
* **Free:** recipes of packages, documentation, the small programs in `src/shell/apps`.

### Open work: programs from other systems

The owner wants programs made for other distributions, and AppImages, to run on Andesite and to
be found and installed in Software. The design, a tested core and a list of pieces that can be
built side by side are in [docs/compat.md](docs/compat.md). Any agent may take a piece:

1. Read the whole page, then choose a piece whose requirements are in `main` and that nobody has.
   Search the open pull requests for its number, for example `compat C3`.
2. Claim it before you write code: on the owner's message board if you can reach it, otherwise
   with a draft pull request called `compat C3: ...`. A claim without a commit for a day is free
   again.
3. Change only the files named for that piece. If you need another one, say so in the pull
   request instead. The rules under *What must stay protected* hold for every piece.

### The website

Every change to `site` in `main` is public a moment later. Correct a wrong fact or a fault
there, and nothing else: new claims, a new look and changes to the workflow that publishes it
are for the owner.

## Only the owner of the repository

Prepare these if you were asked to, and then stop:

* **Publishing.** Never start *Build and publish* with *Publish* ticked, never create a
  release or a tag. The tick is set by default, so a test build has to say
  `-f publish=false`.
* **The signing key.** Never create, replace or delete `keys/andesite.pub` or the secret
  `ANDESITE_SIGNING_KEY`, not even for a moment. Every installed system trusts that key.
* **The licence** of Andesite's own code (`LICENSE`).
* Settings of the repository, its secrets and who has access.

## Checks

Without root and without an image, from the root of the repository:

```sh
make host
make lint
make test-image test-tools test-sysuser test-service test-splash
make test-installer test-installer-ui test-installer-repo test-initramfs test-boot-tools
tests/quarry/run.sh
tools/buildall --dry-run
```

As root: `tests/daemon/run.sh`. For anything under `src/shell`, with the packages that
[check.yml](.github/workflows/check.yml) installs:

```sh
meson setup build/desktop src/shell --werror
meson compile -C build/desktop
meson test -C build/desktop --print-errorlogs
sudo tests/accessibility/run build/desktop
```

A fix comes with a test that fails without it, where that is possible. In the pull
request, say what you ran and what you did not run. That it compiles on another
distribution does not show that it builds in Andesite, and only a test build shows that
the image starts.

Build a package with `sudo tools/buildall NAME`, and the whole system as
[docs/building.md](docs/building.md) says.

## Where to read on

[Architecture and recipe format](docs/ARCHITECTURE.md),
[packaging](docs/packaging.md), [the desktop](docs/shell.md),
[services and boot](docs/services.md), [accessibility](docs/accessibility.md),
[releases](docs/releasing.md).
