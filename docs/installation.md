# Installation

## What you need

A 64-bit x86 computer with BIOS or UEFI (Secure Boot off), 1 GiB of memory for a
text-mode system or 2 GiB for the desktop, and a disk of at least 2, 3 or 8 GiB
for the minimal, standard and desktop profiles, respectively. The automatic
encrypted layout requires 1 GiB more for its separate boot partition (3, 4 or 9 GiB).

## Choose and verify an image

From the same [release](https://github.com/metecode67/andesite-linux/releases),
download `SHA256SUMS` and one ISO: `andesite-…-x86_64.iso` for the desktop,
or `andesite-…-standard-x86_64.iso` for text mode. Keep the original names and
put the two files in a directory of their own. From that directory, on Linux run:

```sh
sha256sum --check --ignore-missing SHA256SUMS
```

The checksum list covers both images. You only need to download one. Continue
only if the command succeeds **and prints your ISO's filename followed by
`: OK`**. If it fails, check that both files came from the same release and
download them again before booting or writing the image.

This check detects a damaged or incomplete download; the checksum list is not
itself a signature proving who produced the image. Download both files from the
project's official release page rather than an untrusted source.

## Make the medium

In a virtual machine, attach the verified ISO as a virtual DVD; no USB write is
needed. You can also burn the ISO to a DVD. To make a bootable USB stick on
Linux, run the following before and after plugging it in:

```sh
lsblk -o PATH,MODEL,SIZE,TYPE,TRAN,MOUNTPOINTS
```

Identify the new disk by its model and size. Unmount any mounted partitions on
the stick first. **Writing the image erases the entire target disk.** In the
example below, replace the ISO filename with the one you verified and
`/dev/sdX` with the stick's whole-disk path (type `disk`), not a partition.
Run the command as root:

```sh
dd if=andesite-1.0-x86_64.iso of=/dev/sdX bs=4M conv=fsync,nocreat status=progress
```

Wait for `dd` to finish before removing the stick. Start the computer from it.
The desktop image offers both desktop and text sessions. The menu also offers
safe graphics for screens that stay black, a serial console and **Copy to memory**.
The user of the live system is `live`, without a password; `doas` runs a command
as root.

If you chose **Copy to memory**, leave the stick connected until the live session
starts. Before unplugging it, run:

```sh
findmnt -n -o FSTYPE --mountpoint /run/live/medium
```

If it prints `tmpfs`, the live system and its installer packages are in memory.
If it prints anything else or nothing, leave the stick connected. A failed copy
or too little memory can leave the live system running from the stick.

The live system finds a wired network by itself. Wireless networks are in the
quick settings of the desktop; in text mode, start the wireless utility:

```sh
iwctl
```

At its prompt, list the wireless devices, then scan for nearby networks. Replace
`wlan0` with the device name from the list and `Network name` with the network
you want to join. Wait for the scan to finish; repeat `get-networks` if necessary.

```
device list
station wlan0 scan
station wlan0 get-networks
station wlan0 connect "Network name"
```

Enter the Wi-Fi password when prompted, not on the command line. Type `exit`
to return to the shell.

## Install

On the desktop, choose "Install" in the welcome window. In text mode, run
`andesite-install`. Both show a summary before changing a disk and use the same
program to do the work. The graphical installer starts with the language,
always installs the *desktop* profile, and asks for keyboard, time zone, disk
and encryption, your account and computer name (with autologin), and look; it
does not ask about SSH or a separate root password. Super+Alt+S turns the screen
reader on or off there, and that choice is kept at the login screen and for the
first user. Text mode asks for:

1. the keyboard and the time zone,
2. the disk and whether to encrypt it, or your own partitions,
3. the software profile the medium can install: *minimal* (the base system),
   *standard* (text mode with editors, network and hardware tools) or *desktop*
   (the Andesite desktop on Wayland, with a terminal, browser and sound), and
   whether to start the SSH server,
4. the host name and your account, including whether root gets a separate
   password.

Neither installer needs a network: the medium carries the packages for the
profiles it offers. Then there is a summary. In text mode, disk installs also
require you to type `erase` after the summary; the graphical installer shows a
confirmation instead. Nothing is written to a disk before you confirm it. The
log is in `/var/log/andesite-install.log`, also on the new system.

In disk mode, the installer erases the whole disk and writes a GPT with

| Partition | Size | Use |
|-----------|------|-----|
| 1 | 1 MiB | BIOS boot loader |
| 2 | 512 MiB | EFI system partition, `/boot/efi` |
| 3 | 1 GiB | `/boot`, ext4, only with encryption |
| last (3 without encryption, 4 with) | the rest | `/`, ext4, in LUKS2 with encryption |

GRUB is installed for both BIOS and UEFI, so the disk starts in either kind of
computer. Unless a manual layout provides a swap partition or you set `SWAP=0`,
swap is a file, `/swapfile`. With the default `SWAP=auto` it is sized from RAM
and free space, at most 4 GiB; a number sets its size in MiB if there is room.
With encryption it is encrypted too. On a kept root file system the installer
will not overwrite an existing `/swapfile`. Move it first, or set `SWAP=0` and
configure swap yourself. On Btrfs an active swap file prevents snapshots of its
containing subvolume. Use a swap partition if you snapshot `/` or if the file
cannot be allocated on one device with the `single` data profile.

### Your own partitions

In the text installer, choose "Use partitions that I have made myself" instead of a
disk. You can open a shell to run `cfdisk`, and then say what each partition is for
and whether it is formatted. Check the partition requirements before you continue.
Encryption is not available in manual mode: `ENCRYPT` works only with `MODE=disk`.

* One partition for `/`. Use a Linux file system such as ext4. FAT cannot
  store the ownership and permissions the system needs.
* Under UEFI, one FAT EFI system partition mounted on `/boot/efi` or `/efi`.
  Choose `keep` to share an existing EFI partition with another system.
  Choosing `vfat` formats it and erases its contents.
* Under BIOS with a GPT, a 1 MiB partition of the type "BIOS boot". It has no
  mount point.

Unmount partitions and disable swap on the target devices before installing.
Do not assign a device more than once, or a disk and one of its partitions in the
same plan. Give each file system a different mount point. For mount points other
than `/`, use absolute paths such as `/home`, with only letters, digits, `.`, `_`
and `-` in each component, no trailing slash, and no `.` or `..` components. Leave
`/dev`, `/proc`, `/sys`, `/run` and their subdirectories to the system. The
installer checks that the required formatting tools are available. It rechecks
the whole storage plan immediately before it starts writing.

When `BOOT_DISK` is not specified, the installer looks for a single whole disk
behind the root partition, including through mapped devices. If that inspection
succeeds but there is no single partition-backed disk (for example, root spans
two disks), UEFI uses just the EFI system partition. Under BIOS, specify the
intended whole disk in the answer file, or `BOOT_DISK=none` if you will provide
a boot loader yourself. If the device topology cannot be inspected, automatic
selection fails on either firmware. Do not select a whole device used directly
as a file system or swap as the BIOS boot disk.

Use `DEVICE:swap:keep` for an **existing swap partition**. To erase a partition
and initialize it as swap, select **Create swap** for a partition that is not
swap yet, or specify `DEVICE:swap:mkswap` in the answer file. Either option
disables automatic creation of a swap file.

## Without questions

`andesite-install --answers FILE` takes the answers from a file and installs
without asking. In the default disk mode it **erases the disk named by `DISK`**;
in manual mode it formats or makes swap on every partition whose action is not
`keep`. Use `--check` to check without installing or changing a disk. Lines are
`KEY=value` (a space before `=` is not allowed; spaces after it are part of the
value); values are not expanded by a shell. A value of at least two characters
enclosed in matching single (`'`) or double (`"`) quotes loses only that
surrounding pair (the graphical installer writes values in double quotes).
Unmatched quotes and everything else are literal.
`#` starts a comment only at the beginning of a line, after optional spaces.
With `-` as the file, the answers are read from standard input. Each key can
appear once. Keep the file under 64 KiB and restrict access to it because it
contains passwords.

Check the settings before installing. This command validates the answers,
probes the selected devices and checks the packages when they come from a local
repository.

```sh
doas andesite-install --answers ./answers --check
```

| Key | Meaning | Default |
|-----|---------|---------|
| `MODE` | `disk` (erase `DISK`) or `manual` (use `MOUNTS`) | `disk` |
| `DISK` | the disk, such as `/dev/sda` | |
| `ENCRYPT`, `PASSPHRASE` | `yes` for LUKS2, and its passphrase; only with `MODE=disk` | `no` |
| `MOUNTS` | `DEVICE:MOUNTPOINT:ACTION`, separated by spaces. For swap use `DEVICE:swap:keep` or `DEVICE:swap:mkswap`; for other file systems the actions are `keep`, `ext4`, `vfat`, `btrfs` or `xfs` | |
| `BOOT_DISK` | with `manual`: disk for the BIOS loader, or `none` | inferred if possible; see above |
| `SWAP` | swap file in MiB, `0`, or `auto`; a number sets the size when there is room, while `auto` is at most 4 GiB | `auto` |
| `HOSTNAME`, `TIMEZONE` | | `andesite`, `UTC` |
| `KEYMAP` | keymap of the text console, such as `de-latin1` | `us` (kernel default) |
| `XKB_LAYOUT`, `XKB_VARIANT` | keyboard of the desktop | as `KEYMAP` |
| `LANGUAGE` | such as `de_DE.UTF-8` (letters and underscores, then `.UTF-8`) | `C.UTF-8` |
| `PROFILE` | `minimal`, `standard` or `desktop` | `standard` |
| `PACKAGES` | extra repository package names, separated by spaces | |
| `USER_NAME`, `USER_FULLNAME`, `USER_PASSWORD` | the first user; `USER_PASSWORD` is required when `USER_NAME` is set. With `PROFILE=desktop` and no `USER_NAME`, the first-start assistant creates the account; other profiles need `USER_NAME` or `ROOT_PASSWORD` | none |
| `USER_ADMIN` | may administer the system | `yes` |
| `AUTOLOGIN` | with `desktop` and `USER_NAME` set, log that user in without a password | `no` |
| `COLOR_SCHEME`, `ACCENT`, `DESKTOP_STYLE` | desktop look for the first user (`desktop` with `USER_NAME` set): `dark`, `light` or `auto`; accent `ember`, `blue`, `teal`, `green`, `yellow`, `red`, `pink`, `purple` or `slate`; style `taskbar` or `dock` | `dark`, `ember`, `taskbar` |
| `SCREEN_READER` | `yes`: with `desktop`, speech is on at the graphical login screen and in the first user's desktop | `no` |
| `ROOT_PASSWORD` | empty: root cannot log in; then `USER_ADMIN` must be `yes` | |
| `SSH` | start the SSH server at boot | `no` |
| `KERNEL_OPTIONS` | added to the kernel command line; a `console=ttyS…` option also enables the serial console in GRUB | |
| `REPO` | package repository: a directory, `file:///` URL or HTTP(S) URL | the medium, then the live system’s `/etc/quarry.d/` files |
| `FINISH` | `reboot`, `poweroff` or `nothing`; interactive installs ask separately at the end | `nothing` |

The template in `/usr/share/doc/andesite-install/answers.example` leaves the
whole-disk target and the example user's password blank. Edit a private copy
(mode `600`), not the shipped file, and run the `--check` command above first.

For a local repository (a directory or a `file:///` URL), install the repository's
**public** signing key from a trusted source in `/usr/share/quarry/keys/` before
running `--check` or installing, or use an index signed by a key already trusted
there. The installer passes `--repo` to Quarry without `--key`, and Quarry trusts
only keys ending in `.pub` in that directory; without a matching key it fails
with `no trusted keys` or `BAD SIGNATURE`. For example:

```sh
doas install -m 644 /path/to/local.pub /usr/share/quarry/keys/local.pub
```

All keys in that directory are trusted for all signed repositories, and packages
may run install scripts as root. See [Quarry](quarry.md#repositories) for trust
and key handling.

For a local repository, both `--check` and installation verify the signed index
and that it contains every package of the profile, resolve dependencies and
check every selected archive against the index before preparing the disk. This
includes extra packages, firmware selected for this machine and `cryptsetup`
for encrypted installations. Reading the archives can take a few minutes on
slow media. The installer reads them in place and removes its temporary package
database afterwards.

For a network installation, set `REPO` to an HTTP(S) URL. If the medium
has no package directory and `REPO` is empty, the installer uses the live
system's `/etc/quarry.d/` files. With these sources, `--check` stays offline.
After confirmation and before preparing the disk, the installer fetches the
indexes and checks that it can resolve the entire package list. It downloads
the packages during installation, so keep the network connected.

For a computer without a screen, add `sshd=PASSWORD` to the kernel command line of
the live system: it sets the password of the user `live` and starts the SSH
server. Use a long, random, one-time password made of letters and digits, and
never reuse a password from another account.

**Use this only on a trusted network.** The password stays in clear text in
`/proc/cmdline`, which other local users can read. Anyone who logs in as `live`
can run commands as root with `doas` without another password. Shut down the
live system when you are finished.

## Afterwards

* Run `doas quarry upgrade` to update all packages. To add one, give its name,
  for example `doas quarry install vim`. See [Quarry](quarry.md) for more.
* To change the boot menu, edit `/etc/default/grub` as root and run
  `doas grub-mkconfig -o /boot/grub/grub.cfg`.
* After changing `/etc/mkinitramfs.conf`, run `doas mkinitramfs` to rebuild the
  initramfs for each installed kernel.

[services.md](services.md) explains how to turn services on and off.

## When it does not start

* A black screen after the menu: take "Safe graphics", which adds `nomodeset`.
* "The root device was not found": the initramfs has a rescue shell. `blkid` shows
  the disks. A missing driver goes into `MODULES_ADD` in `/etc/mkinitramfs.conf`;
  change it from the repair shell below and run `mkinitramfs`.
* The computer does not show the disk: start the medium in the mode (BIOS or UEFI)
  that you installed in, or choose the disk in the firmware's boot menu.

### Repair from the live system

Boot the live medium. Start a root shell with its own mount namespace, so that
its mounts stay separate from the live session:

```sh
doas unshare --mount --propagation private bash
```

In that shell, identify the installed disk by its model and size. Do not use
the live medium. Substitute your own UUIDs below and stop if any command fails.

```sh
lsblk -o NAME,SIZE,MODEL,FSTYPE,LABEL,UUID,MOUNTPOINTS
target=$(mktemp -d)
```

Choose **one** way to mount the installed root:

* **Unencrypted:** mount the root filesystem with
  `mount UUID=ROOT_UUID "$target"`. The automatic installer labels it `andesite`.
* **Encrypted:** the automatic installer puts `andesite-boot` on partition 3
  and the LUKS container on partition 4. Open the container using its existing
  passphrase, then mount the filesystem inside it:

  ```sh
  cryptsetup open /dev/disk/by-uuid/LUKS_UUID andesite-rescue &&
    mount /dev/mapper/andesite-rescue "$target"
  ```

Run `cat "$target/etc/fstab"` and compare its UUIDs with `lsblk -f`. If this
is not the installation you want, stop. Mount any separate filesystems needed
for the repair at their installed paths. In particular:

* If `fstab` lists a separate `/boot`, run `mount UUID=BOOT_UUID "$target/boot"`
  before mounting `/boot/efi` or changing kernels or initramfs. Otherwise a new
  kernel or initramfs can end up hidden beneath it.
* If it lists an EFI system partition at `/boot/efi`, run
  `mount UUID=EFI_UUID "$target/boot/efi"`. For a manual layout, use the mount
  point recorded in that system's `fstab`. Do not mount the BIOS boot partition.

Check the mounted tree with `findmnt -R "$target"`. Then prepare the system
filesystems and enter the installation:

```sh
mount -t proc proc "$target/proc" &&
mount --rbind /dev "$target/dev" &&
mount --rbind /sys "$target/sys" &&
mount -t tmpfs -o mode=0755 tmpfs "$target/run" &&
mkdir -p "$target/run/udev" &&
mount --bind /run/udev "$target/run/udev" &&
chroot "$target" /bin/bash
```

After the repair, type `exit` to leave the chroot. In the rescue shell, `cd /`
and run `umount -R "$target"`; if it reports a busy mount, stop and close anything
still using it. After unmounting, run `cryptsetup close andesite-rescue` only
if you opened that mapping, then `rmdir "$target"` and `exit`.
