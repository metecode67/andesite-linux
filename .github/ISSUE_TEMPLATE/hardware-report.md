---
name: Hardware report
about: Report what worked or failed on a physical computer
title: "[Hardware] "
---

Thank you for trying Andesite. Partial reports and failures are useful, too.
Include only tests you actually performed. You do not need to install Andesite,
change firmware settings or repeat a destructive operation to submit a report.

## System tested

- Andesite release and ISO filename (or source commit):
- Computer make and model (or mainboard model for a custom PC):
- CPU, graphics, memory:
- Wi-Fi, Bluetooth and sound device models (if known):
- Boot mode (UEFI / BIOS / unknown):
- Session (live desktop / live text / installed desktop / installed text):

## Results

Replace `Not tested` with `Works`, `Partly works` or `Fails` only for tests
you performed. Briefly describe what you checked, not just whether it is listed
as a supported device.

| Feature | Result | Notes |
| --- | --- | --- |
| Boot from installation medium | Not tested | |
| Display / graphics | Not tested | |
| Keyboard / pointer | Not tested | |
| Storage detection | Not tested | |
| Wired network | Not tested | |
| Wi-Fi | Not tested | |
| Bluetooth | Not tested | |
| Sound output / input | Not tested | |
| Suspend / resume | Not tested | |
| Installation and boot from the installed disk | Not tested | |

## Optional graphics performance details

- Wayland EGL probe exit status and any `renderer:` lines under
  `Wayland platform:` (if checked):
- Display resolution and refresh rate:
- Video codec and resolution, decoder actually in use, dropped output frames
  and CPU time (if checked):

See the [graphics performance checks](https://github.com/metecode67/andesite-linux/blob/main/docs/desktop.md#checking-graphics-performance).
These renderer lines describe the probe's own contexts, not the desktop or app.
If the probe ran but printed no Wayland renderer, say so. A working display or
virtual-machine boot is not proof of accelerated graphics.
Leave untested fields blank; do not install extra packages just for a report.

## Problems (if any)

What were you doing, and what did you expect to happen? What happened instead?
If you already tried a safe workaround, describe the result.

This is a public issue. A short, relevant, redacted error message is enough.
Do not attach the installer answer file, full unreviewed logs, passwords,
disk-encryption passphrases or keys. Remove usernames, hostnames, serial
numbers, UUIDs, network names and addresses from anything you share.

