Andesite is a Linux distribution compiled from upstream source, with a desktop, settings, app store and installer of its own.

**This is an early version. So far it has only been tested in virtual machines.** Use a spare computer, or run it from the USB stick without installing it. The installer erases the whole disk you choose.

## Which file

| File | What it is |
|---|---|
| `andesite-…-x86_64.iso` | The desktop. This is the one most people want |
| `andesite-…-standard-x86_64.iso` | Text mode only, smaller |
| `SHA256SUMS` | To check that a download is complete |
| `andesite-…-sources-….tar`, `andesite-…-sources.txt` | The source code of the software in it |

It needs a 64-bit PC with BIOS or UEFI and 2 GB of memory. Write the ISO to a USB stick with balenaEtcher, or Rufus in DD mode, and start the computer from it. Turn Secure Boot off. More in the [installation guide](https://github.com/metecode67/andesite-linux/blob/main/docs/installation.md).

## Tested automatically before publishing

Starting from a disc and a USB stick, on BIOS and UEFI; both installers; an encrypted disk; first start, login, locking and shutting down; the web browser.

## Not tested, or missing

- Real Intel, AMD and NVIDIA graphics, Wi-Fi, Bluetooth, sound, sleep: the drivers are there, but nobody has tried them yet.
- A screen reader (Orca with eSpeak NG) is included and Super+Alt+S turns it on and off in the desktop, on the login and lock screens, in the first-start assistant and in the installer. There is no braille, the terminal is not described, and Andesite's own programs are in English only.
- No video calls and no copy-protected video in the web browser.

Reports of what works and what does not are welcome as [issues](https://github.com/metecode67/andesite-linux/issues), with the model of the computer.
