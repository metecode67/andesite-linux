# Services

Andesite starts with [dinit](https://davmac.org/projects/dinit/): it is process
1, starts services in the order of their dependencies, in parallel where it can,
and restarts them if they fail. You talk to it with `service`, or with
`dinitctl` directly. The desktop shows the same services in Settings.

## Everyday use

```sh
doas service list         # Show running state and boot settings
doas service list -a      # Also show the parts of the boot sequence
doas service status sshd  # Inspect one service
service logs sshd         # Show messages for sshd
service logs              # Read the system log, /var/log/messages
```

Without access to the running service manager, `service list` still shows the
boot settings, but reports `?` for the running state. Root and members of
`adm` can read the system logs; the installer adds administrators to `adm`.
Use `service logs -f sshd` to follow matching entries in
`/var/log/auth.log` and `/var/log/messages`. It does not follow a service's
own logfile or dinit log buffer.

Choose the command for the change you want:

| To change sshd | Command |
| --- | --- |
| Start or stop it now, without changing the boot setting | `doas service start sshd` or `doas service stop sshd` |
| Start it at boot, without starting it now | `doas service enable sshd` |
| Remove its boot link, without stopping it now | `doas service disable sshd` |
| Enable it at boot and start it now | `doas service enable --now sshd` |
| Disable it at boot and stop it now | `doas service disable --now sshd` |
| Restart it, or start it if stopped | `doas service restart sshd` |
| Send SIGHUP to reload its configuration | `doas service reload sshd` |

With `--now`, the boot setting is handled first. A failure does not undo boot
setting changes that have already succeeded. After a failed command, use
`service list` to check the **AT BOOT** column before retrying. The name-first
form also works, for example `doas service sshd restart`.

**AT BOOT** shows whether a service has its own boot link. A `-` does not
prevent dinit from starting it as a dependency. For example, `iwd` requires
`dbus`, so enabling `iwd` can start `dbus` at boot even without a link for
`dbus` itself.

### Check the firewall before changing it

Installing or upgrading `nftables` does not change whether its service starts
at boot. Use `doas service list` to check **AT BOOT**. Its **STATE** can be
`done`: this is a scripted service that loads rules and exits, not a running
daemon. To inspect the rules the kernel is using now, including any loaded
separately, run `doas nft list ruleset`.

Read `/etc/nftables.conf` before starting or restarting the service. The
shipped file replaces the whole ruleset and does not allow new incoming SSH
connections from other computers. Stopping the service flushes the entire
ruleset, including rules loaded separately. If you manage the machine over
SSH, arrange console access before changing the rules or rebooting with a
changed configuration.

## How the system starts

1. The boot loader loads the kernel and the initramfs, which shows the splash,
   finds the root file system, unlocks it if it is encrypted, mounts it read-only
   and starts dinit. Escape hides the splash and shows the messages.
2. `sysinit` collects early boot: `early-fs` mounts the kernel's file systems and
   makes the device nodes of modules that load on first use,
   `udevd`, `udev-coldplug` and `udev-settle` set up devices, `root-fs` checks
   the root file system and makes it writable, `local-fs` handles `/etc/fstab`,
   `/etc/crypttab` and swap, `tmpfiles` creates volatile files. `modules`,
   `sysctl`, `hostname`, `hwclock`, `random-seed`, `loopback`, `vconsole` and
   `syslogd` do what their names say.
3. `network` waits for the services linked in `/etc/dinit.d/network.d`,
   such as `dhcpcd` when enabled. An IP address may arrive later.
4. `services` starts the services linked in `/etc/dinit.d/boot.d`. Enabling
   `iwd` puts its link here; its service file still orders it before `network`.
5. `login` starts the login prompts on tty1 to tty6, the graphical login if it is
   installed, and prompts on serial lines named by `console=ttyS0` and the like on
   the kernel command line.
   The graphical login starts once its startup dependencies and ordering conditions
   are satisfied, rather than waiting for every enabled service in steps 3 and 4.
   It still waits for `live-setup` on the live image, and for `dhcpcd` and `iwd` when
   they are starting, because `andesited` is ordered after them.

At shutdown the services stop in the reverse order; then
`/usr/lib/dinit/shutdown-hook` turns off swap and unmounts the file systems.
An executable `/etc/dinit/shutdown-hook` replaces it.

If early boot fails, dinit asks what to do and offers a recovery shell. These
words on the kernel command line help too (press `e` in the boot menu):

| Word | Effect |
|------|--------|
| `nosplash` | text instead of the splash |
| `single` | a root shell before the services start; leave it to go on |
| `text` | no graphical login this time |
| `fastboot` | no file system checks |
| `forcefsck` | force an ext2, ext3 or ext4 root file system check (when a check would otherwise run) |
| `nomodules` | skip boot-time loading from `modules-load.d` and `modules-load=` |
| `modules-load=foo,bar` | also load the named, comma-separated modules at boot, unless `nomodules` is set |
| `break` | a shell in the initramfs (`break=mount`, `break=init`: later) |

## Settings read during boot

| File | Purpose |
|------|---------|
| `/etc/fstab`, `/etc/crypttab` | file systems, swap, encrypted volumes |
| `/etc/hostname` | host name |
| `/etc/vconsole.conf` | `KEYMAP` and `FONT` of the text console |
| `/etc/locale.conf` | `LANG` for login shells |
| `/etc/modules-load.d/*.conf` | modules to load, one per line |
| `/etc/modprobe.d/*.conf` | module options and blacklists |
| `/etc/sysctl.d/*.conf`, `/etc/sysctl.conf` | kernel settings, `key = value` |
| `/etc/tmpfiles.d/*.conf` | files to create at boot |
| `/etc/syslog.conf`, `/etc/syslog.d` | where messages go |

For `modules-load.d`, `sysctl.d` and `tmpfiles.d`, boot reads one `.conf`
file of each name. The search order is `/etc`, `/run`, then `/usr/lib`.
The selected files are processed in filename order, regardless of their
directory. If readable, `/etc/sysctl.conf` is applied last, so it can override
settings from `sysctl.d`.

## Writing a service

A service is a text file: `/usr/lib/dinit.d/NAME` from a package, or
`/etc/dinit.d/NAME` from you, which wins. `dinit-service(5)` lists every setting.

```
description = Example server
type = process
command = /usr/bin/exampled --foreground
depends-on: sysinit
after: network
log-type = buffer
restart = on-failure
```

* The program stays in the foreground; dinit supervises it. (`type = bgprocess`
  with a `pid-file` exists for programs that cannot.) A job that runs once is
  `type = scripted`, with an optional `stop-command`.
* `depends-on: sysinit` belongs in every service: the file systems, devices and
  the system log are ready then.
* `after: network` only orders. An address may arrive later, so a server should
  listen on the wildcard address. `depends-on: dbus` is for programs that cannot
  run without the bus.
* `log-type = buffer` keeps the output for `service logs`. Programs that use
  syslog(3) appear in `/var/log/messages`, and `service logs` finds them there.
* `ready-notification = pipefd:3` is for programs that can tell when they are
  ready by writing to a descriptor.
* `@meta enable-via network` makes `service enable` hook the service into
  `network`, and `@meta enable-via login` into `login` (the login prompts and
  the graphical login).
* A service name with `@argument` uses the template file without it:
  `getty@tty2` runs the file `getty` with `$1` set to `tty2`.

## In packages

* Install the file with mode 644 to `/usr/lib/dinit.d`, helper scripts to
  `/usr/lib/PACKAGE`.
* `/run` is volatile; `/tmp` is a tmpfs by default. Ship
  `/usr/lib/tmpfiles.d/PACKAGE.conf` for necessary directories and files:

  ```
  d /run/example     0750 example example -
  d /var/lib/example 0700 example example -
  ```

  The boot-time `tmpfiles` service reads these files. The directories must not
  be assumed to exist on an already running system immediately after installing
  the package. If you need them before the next boot, after creating the service
  user run:

  ```sh
  doas /usr/lib/andesite/tmpfiles /usr/lib/tmpfiles.d/PACKAGE.conf
  ```

  Pass the exact configuration file rather than reprocessing every package's
  rules. If an override of that filename exists, use `/etc/tmpfiles.d` first,
  then `/run/tmpfiles.d`, then `/usr/lib/tmpfiles.d` (the boot-time search order).

  Andesite implements a subset of systemd's tmpfiles.d syntax, not all of its
  semantics. Use `d` for directories and `f` for files that should be created
  only if missing (owner and mode may still be updated). In particular, `D`
  creates a directory like `d` does; `F` and `f+` truncate an existing file,
  `w+` appends to an existing file, and `L+` removes and replaces an existing
  path, even if it is a directory. The age field is ignored: it does not schedule cleanup.
  Do not rely on other modifiers or copy a systemd rule without checking it
  against [the Andesite implementation](../packages/andesite-init/tmpfiles).
* Create accounts and enable services in `install.sh`. Both commands also work
  while an image is assembled and do nothing the second time:

  ```sh
  post_install() {
  	/usr/lib/andesite/sysuser example 210 /var/lib/example "Example server"
  	service enable example
  }
  ```

  `sysuser NAME UID HOME COMMENT [GROUP...]` makes a user that cannot log in and a
  group of the same name; `sysuser -g GROUP GID` makes only a group. If the number
  is taken, the next free one below it is used.
* Enable only what a person who installs the package surely wants to run. A
  server that listens on the network stays disabled.
