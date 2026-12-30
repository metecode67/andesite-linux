# Installation

## What you need

A 64-bit x86 computer with BIOS or UEFI (Secure Boot off), 1 GiB of memory for a
text-mode system or 2 GiB for the desktop, and a disk of 2, 3 or 8 GiB for the
minimal, standard and desktop profiles.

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
a copy to memory (the stick can be removed afterwards), safe graphics for
screens that stay black, and a serial console. The user of the live system is
`live`, without a password; `doas` runs a command as root.

The live system finds a wired network by itself. Wireless networks are in the
quick settings of the desktop; in text mode:

```
iwctl station wlan0 connect "Network name"
```

## Install

On the desktop, choose "Install" in the welcome window. In text mode, run
`andesite-install`. Both ask the same questions and use the same program to do the
work. Neither needs a network, because the medium carries the packages.

1. the keyboard and the time zone,
2. the disk, and whether to encrypt it,
3. the software (text mode): *minimal* (the base system), *standard* (text mode
   with editors, network and hardware tools) or *desktop*,
4. the host name and your account.

Then there is a summary. Nothing is written before you confirm it. The log is in
`/var/log/andesite-install.log`, also on the new system.

A disk that the installer may erase gets a GPT with

| Partition | Size | Use |
|-----------|------|-----|
| 1 | 1 MiB | BIOS boot loader |
| 2 | 512 MiB | EFI system partition, `/boot/efi` |
| 3 | 1 GiB | `/boot`, only with encryption |
| last | the rest | `/`, ext4, in LUKS2 with encryption |

GRUB is installed for both BIOS and UEFI, so the disk starts in either kind of
computer. Swap is a file, `/swapfile`, up to 4 GiB; with encryption it is
encrypted too.

### Your own partitions

In the text installer, choose "Use partitions that I have made myself" instead of a
disk. You can open a shell to run `cfdisk`, and then say what each partition is for
and whether it is formatted. Check the partition requirements before you continue.

* One partition for `/`.
* Under UEFI, one FAT EFI system partition mounted on `/boot/efi` or `/efi`.
  Choose `keep` to share an existing EFI partition with another system.
  Choosing `vfat` formats it and erases its contents.
* Under BIOS with a GPT, a 1 MiB partition of the type "BIOS boot". It has no
  mount point.

Unmount partitions and disable swap on the target devices before installing.
Do not assign a disk and one of its partitions in the same plan.
Give each file system a different mount point. Use absolute paths such as
`/home` without trailing slashes, `.` or `..` components. The installer checks
the plan again immediately before it starts writing.

Use `swap:keep` for an **existing swap partition**. To erase a partition and
initialize it as swap, select **Create swap** or specify `swap:mkswap` in the
answer file. Either option disables automatic creation of a swap file.

## Without questions

`andesite-install --answers FILE` takes the answers from a file and **erases the
disk it names without asking**. `--check` only tests the file. Lines are
`KEY=value`, taken literally; `#` starts a comment line. With `-` as the file, the
answers are read from standard input. Each key can appear once. Keep the file
under 64 KiB and restrict access to it because it contains passwords.

Check the settings before installing. This command only reads the file and
probes the selected devices.

```sh
doas andesite-install --answers ./answers --check
```

| Key | Meaning | Default |
|-----|---------|---------|
| `MODE` | `disk` (erase `DISK`) or `manual` (use `MOUNTS`) | `disk` |
| `DISK` | the disk, such as `/dev/sda` | |
| `ENCRYPT`, `PASSPHRASE` | `yes` for LUKS2, and its passphrase | `no` |
| `MOUNTS` | `DEVICE:MOUNTPOINT:ACTION`, separated by spaces. Use `swap:keep` or `swap:mkswap` for swap. File system actions are `keep`, `ext4`, `vfat`, `btrfs` or `xfs` | |
| `BOOT_DISK` | with `manual`: disk for the BIOS loader, or `none` | disk of `/` |
| `SWAP` | swap file in MiB, `0`, or `auto` | `auto` |
| `HOSTNAME`, `TIMEZONE` | | `andesite`, `UTC` |
| `KEYMAP` | keymap of the text console | US |
| `XKB_LAYOUT`, `XKB_VARIANT` | keyboard of the desktop | as `KEYMAP` |
| `LANGUAGE` | such as `de_DE.UTF-8` | `C.UTF-8` |
| `PROFILE` | `minimal`, `standard` or `desktop` | `standard` |
| `PACKAGES` | more packages, separated by spaces | |
| `USER_NAME`, `USER_FULLNAME`, `USER_PASSWORD` | the first user | none |
| `USER_ADMIN` | may administer the system | `yes` |
| `AUTOLOGIN` | log the first user in without a password | `no` |
| `ROOT_PASSWORD` | empty: root cannot log in | |
| `SSH` | start the SSH server at boot | `no` |
| `KERNEL_OPTIONS` | added to the kernel command line | |
| `REPO` | package repository, a URL or directory | the medium |
| `FINISH` | `reboot`, `poweroff` or `nothing` | `nothing` |

An example is in `/usr/share/doc/andesite-install/answers.example`.

For a computer without a screen, add `sshd=PASSWORD` to the kernel command line of
the live system: it sets the password of the user `live` and starts the SSH
server.

## Afterwards

```
doas quarry upgrade                   update everything
doas quarry install NAME              add a program
doas nano /etc/default/grub           change the boot menu, then
doas grub-mkconfig -o /boot/grub/grub.cfg
doas mkinitramfs                      after a change to /etc/mkinitramfs.conf
```

[services.md](services.md) explains how to turn services on and off.

## When it does not start

* A black screen after the menu: take "Safe graphics", which adds `nomodeset`.
* "The root device was not found": the initramfs has a rescue shell. `blkid` shows
  the disks. A missing driver goes into `MODULES_ADD` in `/etc/mkinitramfs.conf`.
* The computer does not show the disk: start the medium in the mode (BIOS or UEFI)
  that you installed in, or choose the disk in the firmware's boot menu.
* To repair an installed system from the live system, mount it and enter it:

  ```
  doas mount /dev/sda3 /mnt
  doas mount /dev/sda2 /mnt/boot/efi
  for d in dev proc sys run; do doas mount --rbind /$d /mnt/$d; done
  doas chroot /mnt
  ```
