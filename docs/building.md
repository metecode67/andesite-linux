# Building and testing Andesite

Run the commands from the repository root on x86-64 Linux. Start with the
checks that work without root or an ISO. They use Bash, Git, Python 3.11 or
later, GNU Make, a C compiler with sanitizer support, Linux headers, the
libzstd development files, zstd, curl and ShellCheck.

## Check a change

```sh
make host
build/host/bin/quarry --version
make lint
make test-tools
tools/buildall --dry-run
tests/quarry/run.sh
```

The host binary goes in `build/host/bin`. The planner reads recipes and the
local index without fetching sources or building the distribution. Restrict
the plan with a package name, for example `tools/buildall -n andesite-shell`.
The build tool tests create their own temporary recipes and package cache.

`make test` runs lint, image planning, the build tool, installer, initramfs,
boot-tool, boot-splash, sysuser, service and CA certificate tests, plus two
builds of the Quarry suite, one plain and one with sanitizers. As root it also runs the daemon
suite. An ISO in `build/images` enables the QEMU tests. For the desktop build
and the exact test dependencies used on Ubuntu, see
[the checks workflow](../.github/workflows/check.yml).

## Build a local image

Use a dedicated checkout on a build machine or VM you control. The build
executes recipes as root and needs working mount and network namespaces,
chroot and OverlayFS. To put the build tree outside the checkout, set
`ANDESITE_BUILD` to the same absolute directory for all steps, including
under sudo. The bootstrap uses `ANDESITE_JOBS` for parallelism unless
`MAKEFLAGS` is already set. On a container filesystem that cannot host
an OverlayFS upper layer, see [package build options](packaging.md).
The [build host action](../.github/actions/prepare/action.yml)
lists the compiler, archive, filesystem and image tools. Its disk cleanup
step removes preinstalled SDKs on disposable CI runners, so skip that step
on a development machine.

### Initialise a local package repository

The checkout ships a project public key. For an independent test build,
create a local pair **before** building packages. The command below replaces
`keys/andesite.pub` in this checkout if the secret key is absent. Keep this
checkout separate from release builds. Never commit the local key pair.

```sh
make host
ANDESITE_NEW_KEY=1 tools/mkrepo --require-signature
```

Keep the same keys for subsequent builds. The Quarry package includes the
public key, and the image builder checks the repository against it.

### Build the seed, packages and image

```sh
sudo make bootstrap
sudo make packages PKGS="--self-host"
sudo make repo
sudo make iso
```

- Bootstrap builds the cross compiler and checks the native seed. After an
  interruption, rerun the same command to skip completed steps. On a seed
  from before the Bash working directory fix, remove the `bash` and `check`
  stamps in `build/stage1.stamps/` and rerun bootstrap to refresh the shell.
- `--self-host` rebuilds the packages compiled with the stage1 seed using
  Andesite's own packages. Check that `build/repo/.seed-built` is empty
  before assembling the image.
- Package logs are in `build/logs/<name>.log`. To work on one package and its
  dependencies, use `sudo make packages PKGS="quarry"`. Rerun the full
  package build before assembling the image.
- The repository step checks dependencies and file conflicts and signs
  the index. The ISO goes in `build/images/`. To select a profile explicitly,
  replace the last command with `sudo image/build --profile minimal`.
  The other choices are `standard` and `desktop`.

## Boot in QEMU

Install QEMU for x86, qemu-img and xorriso. UEFI tests also need OVMF.
To try an installation on a disposable virtual disk, run the first command,
install Andesite in the guest, then shut it down. The second command boots
only the installed disk, even while the ISO is still in `build/images`.

```sh
image/run -u -d ./test.qcow2
image/run -u -D -d ./test.qcow2
```

Omit `-u` for BIOS. Without `-D` the launcher picks the newest ISO unless
you supply its path. It creates a 12 GiB disk only when an ISO is available.
Paths you supply are relative to your current directory. Use `-s` for a
serial console and `--` for extra QEMU options, as in
`image/run -s -- -snapshot`. KVM is used when available. Set
`ANDESITE_NO_KVM=1` to run with software emulation.

To see the available tests and run a single BIOS boot against the newest
image, use

```sh
tests/boot/run --list
tests/boot/run -k live_bios
```

Run `tests/boot/run` for the suite. It uses disposable guest disks and writes
logs, screenshots and disk images under `build/test/boot/<test>/`. Copy any
results you want to retain before rerunning that test or using `make clean`.

See [packaging](packaging.md) for recipe changes, [installation](installation.md)
for the live medium and installer and [releasing](releasing.md) for the
separate publishing workflow.
