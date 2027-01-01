# Building and testing Andesite

Run the commands from the repository root on x86-64 Linux. Start with the
checks that work without root or an ISO. They use Bash, Git, Python 3.11 or
later, GNU Make, a C compiler with sanitizer support, Linux headers, the
libzstd development files, zstd, curl and ShellCheck. `make test` also needs
the packages installed by the `checks` job in
[the checks workflow](../.github/workflows/check.yml), including
`bubblewrap`; on Ubuntu, run `make test-ca-certificates` with `sudo` when
unprivileged user namespaces are restricted.

## Check a change

```sh
make host && "${ANDESITE_BUILD:-build}/host/bin/quarry" --version
make lint
make test-tools
tools/buildall --dry-run
tests/quarry/run.sh
```

The host binary goes in `build/host/bin` by default (under `$ANDESITE_BUILD`
when that is set). The planner reads recipes and the local index without
fetching sources or building the distribution. Restrict the plan with a
package name, for example `tools/buildall -n andesite-shell`. The build tool
tests create their own temporary recipes and package cache.

`make test` runs lint, image planning, the build tool, installer, initramfs,
boot-tool, boot-splash, sysuser, service and CA certificate tests, plus two
builds of the Quarry suite, one plain and one with sanitizers. As root it also
runs the daemon suite. An ISO in `build/images` enables the QEMU tests. For the
desktop programs and the exact test dependencies used on Ubuntu, see
[the checks workflow](../.github/workflows/check.yml). For per-process idle CPU and memory
measurements, see [the desktop sampler](../tests/perf/README.md).

## Build a local image

Use a dedicated checkout on a build machine or VM you control. The build
executes recipes as root and needs working mount and network namespaces,
chroot and OverlayFS. The host needs network access to download source
archives into `build/sources` unless they are already cached there; package
builds run offline inside the chroot by default (only a recipe with
`options=(net)` gets the network). To put the build tree outside the checkout,
export `ANDESITE_BUILD` in your shell, for example
`export ANDESITE_BUILD=/srv/andesite-build`. Choose an absolute path without
spaces: the host Makefile splits it even if you quote the shell argument.
Use the same directory under sudo. Pass it on sudo's command line, for example
`sudo ANDESITE_BUILD=/srv/andesite-build make bootstrap`, or use
`--preserve-env`; plain `sudo` drops it. The paths beginning `build/` below
are then under that directory. The bootstrap uses `ANDESITE_JOBS` for
parallelism unless `MAKEFLAGS` is already set; pass `ANDESITE_JOBS` through
sudo the same way. On a container filesystem that cannot host an OverlayFS
upper layer, see [package build options](packaging.md).
The [build host action](../.github/actions/prepare/action.yml) installs the
host tools for bootstrap, packages and images. Its disk cleanup step removes
preinstalled SDKs on disposable CI runners, so skip that step on a development
machine.

### Initialise a local package repository

The checkout ships a project public key. For an independent test build,
create a local pair **before** building packages. The command below replaces
`keys/andesite.pub` in this checkout if the secret key is absent. Keep this
checkout separate from release builds. Never commit the local key pair.

```sh
make host
ANDESITE_NEW_KEY=1 tools/mkrepo --require-signature
```

On a fresh checkout this creates an empty signed `build/repo/andesite.db`.
Keep the same keys for subsequent builds. The Quarry package includes the
public key, and the image builder checks the repository against it.

### Build the seed, packages and image

```sh
sudo make bootstrap &&
sudo make packages PKGS="--self-host" &&
sudo make repo &&
[ "$(bash .github/scripts/package-slice-ready.sh)" = ready=true ] &&
sudo make iso
```

- Bootstrap builds the cross compiler and checks the native seed. Its step
  logs are `build/logs/stage0-<step>.log` and `build/logs/stage1-<step>.log`.
  After an interruption, rerun the same command to skip completed steps. On a
  seed from before the Bash working directory fix, remove the `bash` and
  `check` stamps in `build/stage1.stamps/` and rerun bootstrap to refresh the
  shell.
- `--self-host` rebuilds the packages compiled with the stage1 seed using
  Andesite's own packages. The last check before `make iso` compares the package
  plan with the cache and requires an existing, empty, regular `.seed-built`
  file in the package repository. Run `bash .github/scripts/package-slice-ready.sh`
  to see the result: `ready=false` means stop, even though the probe exits
  successfully. If you restored a cache without the marker, restore the complete
  matching cache or rebuild from scratch; do not create an empty marker by hand.
- Package logs are in `build/logs/<name>.log`. To work on one package and its
  dependencies, use `sudo make packages PKGS="quarry"`. Rerun the full
  package build before assembling the image.
- The repository step checks dependencies and file conflicts and signs
  the index. The ISO goes in `build/images/`. Without `--profile`,
  `image/build` chooses the largest profile whose packages are all in
  `build/repo`: `desktop`, then `standard`, then `minimal`. To select a
  profile explicitly, replace the last command with
  `sudo image/build --profile minimal` (the other choices are `standard` and
  `desktop`). The file is `andesite-<version>-<arch>.iso` for `desktop`, and
  `andesite-<version>-<profile>-<arch>.iso` otherwise.

## Boot in QEMU

Install QEMU for x86, qemu-img and xorriso (on Debian or Ubuntu:
`qemu-system-x86`, `qemu-utils` and `xorriso`). UEFI tests also need OVMF
(`ovmf`).

For an installation test, give the guest a fresh disk. If the path passed to
`-d` already exists, QEMU attaches that disk writable: installing again can
erase the previous VM. Create a new private directory and keep the path printed
below:

```sh
vm=$(mktemp -d "$HOME/andesite-vm.XXXXXXXX") &&
  disk=$vm/test.qcow2 &&
  printf 'VM disk: %s\n' "$disk" &&
  image/run -u -d "$disk"
```

Install Andesite in the guest and shut it down. In the same shell, boot the
installed disk without the ISO. In a new shell, first set `disk` to the path
printed above.

```sh
image/run -u -D -d "$disk"
```

Omit `-u` for BIOS. Without `-D` the launcher picks the newest ISO unless
you supply its path (or boots an existing disk if there is no ISO). It creates
a 12 GiB disk only when an ISO is available and reuses the file if it already
exists. Paths you supply are relative to your current directory. Use `-s` for
a serial console and `--` for extra QEMU options, as in
`image/run -s -- -snapshot`. KVM is used when available by both `image/run`
and `tests/boot/run`. Set `ANDESITE_NO_KVM=1` to run with software emulation.

To see the available tests and run a single BIOS boot against the newest
image, use

```sh
tests/boot/run --list
tests/boot/run -k live_bios
```

Run `tests/boot/run` for the suite; an optional ISO path selects that image
instead of the newest in `build/images`, `-j` sets how many machines run at
once (default 2) and `-k` filters tests by name. The runner normally skips
desktop-only tests on a text image. Add `--require-all` to fail instead if
any selected test cannot run on that image. It uses disposable guest disks.
Logs and screenshots are under `build/test/boot/<test>/<machine>/`, while
the scratch disks are `build/test/boot/<name>.qcow2` and are recreated by
the next run. Copy any results you want to retain before rerunning that
test or using `make clean`.

The `install_bios` test also serves packages from the host's `build/repo`,
even when you pass an ISO path. Use a repository signed with a key the
installed system trusts. It needs the index, its signature, the `linux` package
and a package the guest does not already have (default `bc`). Use `--package`
to select a different one. The runner checks for these files before starting
the guests. Other tests can run with just the ISO.

To rerun the tests from a CI trial, use a checkout of that run's commit.
Use the verified `images` and `repo` artifacts as a matching pair, not
just two files from the same run number: reruns can replace artifacts.

- For the default serial trial, take both from the same successful
  `image` job attempt. Check both artifact upload steps in its job log.
- For an [opt-in parallel trial](releasing.md#if-a-run-fails), find the
  successful `trial_verified` job attempt and its
  `verified-trial-ATTEMPT` artifact. Read `complete.json` for the exact
  `images` and `repo` artifact IDs and their SHA-256 archive digests.
  Use only that pair and check the artifact IDs and digests; a missing
  or replaced artifact is not interchangeable. The extracted
  `verification.json` in each archive must be identical, and its
  SHA-256 must match the completion record. It identifies the commit,
  run, producer attempt, original artifacts and both successful boot
  receipts; the boot and verification attempts may differ from the
  producer's when failed jobs were rerun. Do not choose by artifact
  name or the latest attempt number alone.

A nonpublishing trial generates its own signing key and builds Quarry with its
public key, so an image may not trust another trial's repository.

Use a fresh output directory. Extract the contents of the `images` artifact
into its `images/` subdirectory (the ISO files), and the `repo` artifact into
its `repo/` subdirectory (the `.qpk` files, `andesite.db` and
`andesite.db.sig` directly inside it). Set `ANDESITE_BUILD` to that absolute
output directory. Use the direct runner with the actual ISO path, rather than
the CI wrapper which uses `build/` paths. For example, for the desktop image
of a 1.0 trial:

```sh
export ANDESITE_BUILD=/path/to/trial-output
tests/boot/run --expect-profile desktop --require-all \
  "$ANDESITE_BUILD/images/andesite-1.0-x86_64.iso"
```

For the text image, use `--expect-profile standard`, omit `--require-all` and
supply its standard ISO filename. Retain the first test's results before
running another; verify the ISO against its included checksum, and record
the commit, run, attempt and ISO checksum with the results. For a parallel
trial, also keep the completion record and the verification file.
If a serial trial only saved `unverified-images-ATTEMPT`, it is not a
matching image/repository pair: do not substitute a repository from another
attempt for `install_bios`. The parallel trial's intermediate
`unverified-trial-*` artifacts are likewise for debugging, not a verified
pair. See [the release guide](releasing.md#if-a-run-fails).

### Compare guest resource sizes

Pass `--vm-size 2cpu-4g` (2 vCPUs, 4096 MiB per guest) or
`--vm-size 8cpu-16g` (8 vCPUs, 16384 MiB) to compare resource budgets.
Without it, each case still gets 2 vCPUs and its usual 2048 or 3072 MiB.
A fixed size defaults to one VM at a time; ordinary tests still default to
two. Only use the larger size on a host with enough CPU and spare RAM;
swapping or overcommitting the host invalidates a comparison.

Set `ISO` to the absolute path of the image under test. For one sample:

```sh
trial=$(mktemp -d) &&
  sha256sum "$ISO" >"$trial/iso.sha256" &&
  ANDESITE_BUILD="$trial" tests/boot/run "$ISO" -k live_bios -j 1 \
    --vm-size 2cpu-4g >"$trial/run.log" &&
  grep 'QEMU launch to live serial prompt' "$trial/run.log"
```

The host's monotonic clock measures QEMU startup, firmware, boot loader
and live system startup through the first serial prompt. It excludes
later package checks and shutdown. This is neither kernel-only boot time
nor time to a usable graphical desktop. Each guest's `command` file records
the CPU model, acceleration mode, vCPU count and RAM. For each size,
alternate baseline and candidate ISOs on the same host at least five times
each, using a fresh trial directory each time. Keep power mode and concurrent
load fixed; report median and range of passing runs with host, QEMU version,
ISO hashes and any failures. Do not compare KVM directly with TCG.

These guest allocations don't emulate the speed, CPU features or GPU of
particular laptops. Check frame pacing, input latency and loaded graphics
throughput on real hardware, recording renderer, refresh rate and power
mode. A `live_browser` pass does not prove GPU acceleration: that case
accepts a responding page even without a WebGL context.

See [packaging](packaging.md) for recipe changes, [installation](installation.md)
for the live medium and installer and [releasing](releasing.md) for the
separate publishing workflow.
